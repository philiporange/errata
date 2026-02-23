#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <openssl/evp.h>

#ifdef __cplusplus
extern "C" {
#endif
int gpu_mine_batch(const char *prefix, int prefix_len,
                   int64_t start_nonce, int64_t nonce_count,
                   int64_t difficulty,
                   int64_t *out_nonce, char *out_hash);
int gpu_available(void);
#ifdef __cplusplus
}
#endif

/* Debug kernel: hash nonce 0 and dump the result */
__constant__ uint32_t kk[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};
__device__ static uint32_t d_rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
__device__ void d_sha256_transform(uint32_t state[8], const unsigned char block[64]) {
    uint32_t W[64];
    for (int i = 0; i < 16; i++)
        W[i] = ((uint32_t)block[i*4] << 24) | ((uint32_t)block[i*4+1] << 16)
             | ((uint32_t)block[i*4+2] << 8) | ((uint32_t)block[i*4+3]);
    for (int i = 16; i < 64; i++)
        W[i] = (d_rotr(W[i-2],17)^d_rotr(W[i-2],19)^(W[i-2]>>10)) + W[i-7]
             + (d_rotr(W[i-15],7)^d_rotr(W[i-15],18)^(W[i-15]>>3)) + W[i-16];
    uint32_t a=state[0],b=state[1],c=state[2],d=state[3],e=state[4],f=state[5],g=state[6],h=state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (d_rotr(e,6)^d_rotr(e,11)^d_rotr(e,25)) + ((e&f)^(~e&g)) + kk[i] + W[i];
        uint32_t t2 = (d_rotr(a,2)^d_rotr(a,13)^d_rotr(a,22)) + ((a&b)^(a&c)^(b&c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

__global__ void debug_hash_kernel(const char *prefix, int prefix_len,
                                   char *result_input, int *result_len,
                                   char *result_hash) {
    /* Only thread 0 runs */
    if (threadIdx.x != 0 || blockIdx.x != 0) return;

    /* Build: prefix + "0" */
    char input[512];
    for (int i = 0; i < prefix_len && i < 500; i++)
        input[i] = prefix[i];
    input[prefix_len] = '0';
    int total_len = prefix_len + 1;

    /* Copy input to output for inspection */
    for (int i = 0; i < total_len && i < 500; i++)
        result_input[i] = input[i];
    *result_len = total_len;

    /* SHA-256 */
    uint32_t state[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                           0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    int offset = 0;
    while (offset + 64 <= total_len) {
        d_sha256_transform(state, (const unsigned char*)(input + offset));
        offset += 64;
    }
    unsigned char pad[128];
    int remaining = total_len - offset;
    for (int i = 0; i < remaining; i++) pad[i] = (unsigned char)input[offset + i];
    pad[remaining] = 0x80;
    int pos = remaining + 1;
    if (pos > 56) {
        while (pos < 64) pad[pos++] = 0;
        d_sha256_transform(state, pad);
        pos = 0;
        for (int i = 0; i < 64; i++) pad[i] = 0;
    }
    while (pos < 56) pad[pos++] = 0;
    uint64_t bits = (uint64_t)total_len * 8;
    for (int i = 0; i < 8; i++)
        pad[56 + i] = (unsigned char)(bits >> (56 - i * 8));
    d_sha256_transform(state, pad);

    const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        unsigned char b0 = (unsigned char)(state[i] >> 24);
        unsigned char b1 = (unsigned char)(state[i] >> 16);
        unsigned char b2 = (unsigned char)(state[i] >> 8);
        unsigned char b3 = (unsigned char)(state[i]);
        result_hash[i*8]   = hx[b0 >> 4]; result_hash[i*8+1] = hx[b0 & 0xf];
        result_hash[i*8+2] = hx[b1 >> 4]; result_hash[i*8+3] = hx[b1 & 0xf];
        result_hash[i*8+4] = hx[b2 >> 4]; result_hash[i*8+5] = hx[b2 & 0xf];
        result_hash[i*8+6] = hx[b3 >> 4]; result_hash[i*8+7] = hx[b3 & 0xf];
    }
    result_hash[64] = '\0';
}

void cpu_sha256(const char *input, int len, char *out_hex) {
    unsigned char hash[32];
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx, EVP_sha256(), NULL);
    EVP_DigestUpdate(ctx, input, len);
    unsigned int hash_len;
    EVP_DigestFinal_ex(ctx, hash, &hash_len);
    EVP_MD_CTX_free(ctx);
    for (int i = 0; i < 32; i++)
        sprintf(out_hex + i * 2, "%02x", hash[i]);
    out_hex[64] = '\0';
}

int main(void) {
    const char *prefix = "787000000032a47cb73cd9489b0f0c712aa7511f34c6d9b6d8c0294bdf366498e1241740275600.123[]";
    int prefix_len = strlen(prefix);

    printf("=== Debug: GPU vs CPU hash for prefix+'0' ===\n\n");

    /* Allocate device memory */
    char *d_prefix, *d_input, *d_hash;
    int *d_len;
    cudaMalloc(&d_prefix, prefix_len);
    cudaMalloc(&d_input, 512);
    cudaMalloc(&d_hash, 65);
    cudaMalloc(&d_len, sizeof(int));
    cudaMemcpy(d_prefix, prefix, prefix_len, cudaMemcpyHostToDevice);

    cudaDeviceSetLimit(cudaLimitStackSize, 4096);
    debug_hash_kernel<<<1, 1>>>(d_prefix, prefix_len, d_input, d_len, d_hash);

    cudaError_t err = cudaGetLastError();
    if (err != cudaSuccess) { printf("Launch error: %s\n", cudaGetErrorString(err)); return 1; }
    err = cudaDeviceSynchronize();
    if (err != cudaSuccess) { printf("Sync error: %s\n", cudaGetErrorString(err)); return 1; }

    char h_input[512] = {0};
    char h_hash[65] = {0};
    int h_len = 0;
    cudaMemcpy(h_input, d_input, 512, cudaMemcpyDeviceToHost);
    cudaMemcpy(&h_len, d_len, sizeof(int), cudaMemcpyDeviceToHost);
    cudaMemcpy(h_hash, d_hash, 65, cudaMemcpyDeviceToHost);

    printf("GPU input (%d bytes): %.*s\n", h_len, h_len, h_input);
    printf("GPU hash: %s\n", h_hash);

    /* CPU */
    char cpu_input[512];
    int cpu_len = sprintf(cpu_input, "%s0", prefix);
    char cpu_hash[65];
    cpu_sha256(cpu_input, cpu_len, cpu_hash);
    printf("CPU input (%d bytes): %.*s\n", cpu_len, cpu_len, cpu_input);
    printf("CPU hash: %s\n", cpu_hash);
    printf("Match: %s\n\n", strcmp(h_hash, cpu_hash) == 0 ? "YES" : "NO");

    /* Now test gpu_mine_batch with INT64_MAX difficulty */
    printf("=== gpu_mine_batch with max difficulty (any hash passes) ===\n");
    int64_t out_nonce = -1;
    char out_hash[65] = {0};
    int found = gpu_mine_batch(prefix, prefix_len, 0, 256,
                                INT64_MAX, &out_nonce, out_hash);
    printf("Found: %d  nonce: %ld  hash: %s\n", found, (long)out_nonce, out_hash);

    if (found) {
        char verify_input[512];
        int vlen = sprintf(verify_input, "%s%ld", prefix, (long)out_nonce);
        char verify_hash[65];
        cpu_sha256(verify_input, vlen, verify_hash);
        printf("CPU verify: %s  Match: %s\n", verify_hash,
               strcmp(out_hash, verify_hash) == 0 ? "YES" : "NO");
    }

    cudaFree(d_prefix); cudaFree(d_input); cudaFree(d_hash); cudaFree(d_len);
    return 0;
}
