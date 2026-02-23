#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <openssl/evp.h>
#include "../src/miner/miner_gpu.cu"

/* Test A: Hash prefix directly from device memory pointer (no local copy) */
__global__ void testA(const char *prefix, int prefix_len, char *out_hash) {
    if (threadIdx.x != 0) return;
    unsigned char hash[32];
    sha256_hash((const unsigned char *)prefix, prefix_len, hash);
    to_hex(hash, out_hash);
}

/* Test B: Copy prefix to local array, then hash local array */
__global__ void testB(const char *prefix, int prefix_len, char *out_hash) {
    if (threadIdx.x != 0) return;
    char local[128];
    for (int i = 0; i < prefix_len; i++) local[i] = prefix[i];
    unsigned char hash[32];
    sha256_hash((const unsigned char *)local, prefix_len, hash);
    to_hex(hash, out_hash);
}

/* Test C: Copy prefix to shared memory, then hash */
__global__ void testC(const char *prefix, int prefix_len, char *out_hash) {
    if (threadIdx.x != 0) return;
    __shared__ char shared[128];
    for (int i = 0; i < prefix_len; i++) shared[i] = prefix[i];
    unsigned char hash[32];
    sha256_hash((const unsigned char *)shared, prefix_len, hash);
    to_hex(hash, out_hash);
}

void cpu_sha256(const char *input, int len, char *out_hex) {
    unsigned char hash[32];
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx, EVP_sha256(), NULL);
    EVP_DigestUpdate(ctx, input, len);
    unsigned int hash_len;
    EVP_DigestFinal_ex(ctx, hash, &hash_len);
    EVP_MD_CTX_free(ctx);
    for (int i = 0; i < 32; i++) sprintf(out_hex + i * 2, "%02x", hash[i]);
    out_hex[64] = '\0';
}

int main(void) {
    cudaDeviceSetLimit(cudaLimitStackSize, 32768);

    const char *prefix = "787000000032a47cb73cd9489b0f0c712aa7511f34c6d9b6d8c0294bdf366498e1241740275600.123[]";
    int prefix_len = strlen(prefix);

    char *d_prefix, *d_hash;
    cudaMalloc(&d_prefix, prefix_len);
    cudaMalloc(&d_hash, 65);
    cudaMemcpy(d_prefix, prefix, prefix_len, cudaMemcpyHostToDevice);

    char cpu_hash[65];
    cpu_sha256(prefix, prefix_len, cpu_hash);
    printf("CPU hash of prefix (%d bytes): %s\n\n", prefix_len, cpu_hash);

    char h_hash[65] = {0};

    testA<<<1, 1>>>(d_prefix, prefix_len, d_hash);
    cudaDeviceSynchronize();
    cudaMemcpy(h_hash, d_hash, 65, cudaMemcpyDeviceToHost);
    printf("Test A (direct device ptr):  %s  %s\n", h_hash,
           strcmp(h_hash, cpu_hash) == 0 ? "MATCH" : "MISMATCH");

    testB<<<1, 1>>>(d_prefix, prefix_len, d_hash);
    cudaDeviceSynchronize();
    cudaMemcpy(h_hash, d_hash, 65, cudaMemcpyDeviceToHost);
    printf("Test B (local array copy):   %s  %s\n", h_hash,
           strcmp(h_hash, cpu_hash) == 0 ? "MATCH" : "MISMATCH");

    testC<<<1, 1>>>(d_prefix, prefix_len, d_hash);
    cudaDeviceSynchronize();
    cudaMemcpy(h_hash, d_hash, 65, cudaMemcpyDeviceToHost);
    printf("Test C (shared mem copy):    %s  %s\n", h_hash,
           strcmp(h_hash, cpu_hash) == 0 ? "MATCH" : "MISMATCH");

    cudaFree(d_prefix);
    cudaFree(d_hash);
    return 0;
}
