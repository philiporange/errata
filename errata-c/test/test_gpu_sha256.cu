#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <openssl/evp.h>

/* ---- Inline the GPU SHA-256 for testing ---- */

__constant__ uint32_t k_test[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

__device__ static uint32_t t_rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
__device__ static uint32_t t_ch(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (~x & z); }
__device__ static uint32_t t_maj(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (x & z) ^ (y & z); }
__device__ static uint32_t t_ep0(uint32_t x) { return t_rotr(x,2) ^ t_rotr(x,13) ^ t_rotr(x,22); }
__device__ static uint32_t t_ep1(uint32_t x) { return t_rotr(x,6) ^ t_rotr(x,11) ^ t_rotr(x,25); }
__device__ static uint32_t t_sig0(uint32_t x) { return t_rotr(x,7) ^ t_rotr(x,18) ^ (x >> 3); }
__device__ static uint32_t t_sig1(uint32_t x) { return t_rotr(x,17) ^ t_rotr(x,19) ^ (x >> 10); }

__device__ void t_sha256_transform(uint32_t state[8], const unsigned char block[64]) {
    uint32_t W[64];
    for (int i = 0; i < 16; i++) {
        W[i] = ((uint32_t)block[i*4] << 24) | ((uint32_t)block[i*4+1] << 16)
             | ((uint32_t)block[i*4+2] << 8) | ((uint32_t)block[i*4+3]);
    }
    for (int i = 16; i < 64; i++)
        W[i] = t_sig1(W[i-2]) + W[i-7] + t_sig0(W[i-15]) + W[i-16];

    uint32_t a=state[0], b=state[1], c=state[2], d=state[3];
    uint32_t e=state[4], f=state[5], g=state[6], h=state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + t_ep1(e) + t_ch(e,f,g) + k_test[i] + W[i];
        uint32_t t2 = t_ep0(a) + t_maj(a,b,c);
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

__device__ void t_sha256_hash(const unsigned char *data, int len, unsigned char *out) {
    uint32_t state[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    int offset = 0;
    while (offset + 64 <= len) {
        t_sha256_transform(state, data + offset);
        offset += 64;
    }
    unsigned char pad[128];
    int remaining = len - offset;
    for (int i = 0; i < remaining; i++) pad[i] = data[offset + i];
    pad[remaining] = 0x80;
    int pos = remaining + 1;
    if (pos > 56) {
        while (pos < 64) pad[pos++] = 0;
        t_sha256_transform(state, pad);
        pos = 0;
        for (int i = 0; i < 64; i++) pad[i] = 0;
    }
    while (pos < 56) pad[pos++] = 0;
    uint64_t bits = (uint64_t)len * 8;
    pad[56] = (unsigned char)(bits >> 56);
    pad[57] = (unsigned char)(bits >> 48);
    pad[58] = (unsigned char)(bits >> 40);
    pad[59] = (unsigned char)(bits >> 32);
    pad[60] = (unsigned char)(bits >> 24);
    pad[61] = (unsigned char)(bits >> 16);
    pad[62] = (unsigned char)(bits >> 8);
    pad[63] = (unsigned char)(bits);
    t_sha256_transform(state, pad);
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (unsigned char)(state[i] >> 24);
        out[i*4+1] = (unsigned char)(state[i] >> 16);
        out[i*4+2] = (unsigned char)(state[i] >> 8);
        out[i*4+3] = (unsigned char)(state[i]);
    }
}

__global__ void test_kernel(const char *input, int input_len, char *output_hex) {
    unsigned char hash[32];
    t_sha256_hash((const unsigned char *)input, input_len, hash);
    const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        output_hex[i*2]   = hx[hash[i] >> 4];
        output_hex[i*2+1] = hx[hash[i] & 0xf];
    }
    output_hex[64] = '\0';
}

/* ---- CPU SHA-256 via OpenSSL ---- */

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

void test_string(const char *label, const char *input, int len) {
    char *d_input, *d_output;
    cudaMalloc(&d_input, len > 0 ? len : 1);
    cudaMalloc(&d_output, 65);
    if (len > 0) cudaMemcpy(d_input, input, len, cudaMemcpyHostToDevice);
    test_kernel<<<1, 1>>>(d_input, len, d_output);
    cudaDeviceSynchronize();
    char gpu_hex[65] = {0};
    cudaMemcpy(gpu_hex, d_output, 65, cudaMemcpyDeviceToHost);
    cudaFree(d_input);
    cudaFree(d_output);

    char cpu_hex[65];
    cpu_sha256(input, len, cpu_hex);

    int match = strcmp(gpu_hex, cpu_hex) == 0;
    printf("  %-15s %s  %s\n", label, gpu_hex, match ? "OK" : "MISMATCH!");
    if (!match) printf("  %-15s %s  (expected)\n", "", cpu_hex);
}

int main(void) {
    printf("=== GPU vs CPU SHA-256 ===\n\n");
    test_string("empty", "", 0);
    test_string("hello", "hello", 5);
    test_string("55 bytes", "1234567890123456789012345678901234567890123456789012345", 55);
    test_string("56 bytes", "12345678901234567890123456789012345678901234567890123456", 56);
    test_string("63 bytes", "123456789012345678901234567890123456789012345678901234567890123", 63);
    test_string("64 bytes", "1234567890123456789012345678901234567890123456789012345678901234", 64);
    test_string("100 bytes",
        "1234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890", 100);
    test_string("128 bytes",
        "12345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789012345678", 128);
    return 0;
}
