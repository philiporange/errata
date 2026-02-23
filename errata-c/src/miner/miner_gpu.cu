#include "miner/miner_gpu.h"

#ifdef ERRATA_CUDA_ENABLED

#include <cuda_runtime.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------------------------
 * Device-side SHA-256 (self-contained, no OpenSSL on GPU)
 *
 * Implements the full SHA-256 algorithm per FIPS 180-4:
 *   - 8 initial hash values (H0..H7)
 *   - 64 round constants (k[0..63])
 *   - Message schedule expansion (W[0..63])
 *   - 64-round compression function
 *   - Proper MD padding (bit 1, zero padding, 64-bit big-endian length)
 * ------------------------------------------------------------------------- */

/* SHA-256 round constants (first 32 bits of the fractional parts of the
 * cube roots of the first 64 primes 2..311) */
__constant__ uint32_t k[64] = {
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

/* Bitwise helpers */
__device__ static uint32_t rotr(uint32_t x, int n) {
    return (x >> n) | (x << (32 - n));
}

__device__ static uint32_t ch(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (~x & z);
}

__device__ static uint32_t maj(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (x & z) ^ (y & z);
}

__device__ static uint32_t ep0(uint32_t x) {
    return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22);
}

__device__ static uint32_t ep1(uint32_t x) {
    return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25);
}

__device__ static uint32_t sig0(uint32_t x) {
    return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
}

__device__ static uint32_t sig1(uint32_t x) {
    return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10);
}

/* SHA-256 compression function: process one 64-byte (512-bit) block.
 * state[8] is updated in place.
 *
 * __noinline__ prevents NVCC from inlining this function, which avoids
 * a compiler optimization bug where the W[64] array gets aliased with
 * the caller's local arrays (pad/buf), producing incorrect hashes. */
__device__ __noinline__ void sha256_transform(uint32_t state[8], const unsigned char block[64]) {
    uint32_t W[64];

    /* Prepare the message schedule W[0..63] */
    /* W[0..15]: direct from the 64-byte block (big-endian 32-bit words) */
    for (int i = 0; i < 16; i++) {
        W[i] = ((uint32_t)block[i * 4    ] << 24)
             | ((uint32_t)block[i * 4 + 1] << 16)
             | ((uint32_t)block[i * 4 + 2] <<  8)
             | ((uint32_t)block[i * 4 + 3]);
    }

    /* W[16..63]: expansion */
    for (int i = 16; i < 64; i++) {
        W[i] = sig1(W[i - 2]) + W[i - 7] + sig0(W[i - 15]) + W[i - 16];
    }

    /* Working variables */
    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];

    /* 64 rounds */
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + ep1(e) + ch(e, f, g) + k[i] + W[i];
        uint32_t t2 = ep0(a) + maj(a, b, c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    /* Add compressed chunk to current hash value */
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

/* Full SHA-256 hash with proper MD padding.
 *
 * data: input bytes of length len
 * out: 32-byte output digest */
__device__ void sha256_hash(const unsigned char *data, int len, unsigned char *out) {
    /* Initial hash values (first 32 bits of the fractional parts of the
     * square roots of the first 8 primes 2..19) */
    uint32_t state[8];
    state[0] = 0x6a09e667;
    state[1] = 0xbb67ae85;
    state[2] = 0x3c6ef372;
    state[3] = 0xa54ff53a;
    state[4] = 0x510e527f;
    state[5] = 0x9b05688c;
    state[6] = 0x1f83d9ab;
    state[7] = 0x5be0cd19;

    /* Process all complete 64-byte blocks */
    int offset = 0;
    while (offset + 64 <= len) {
        sha256_transform(state, data + offset);
        offset += 64;
    }

    /* --- MD padding ---
     * Remaining bytes go into a final block (or two blocks if there is not
     * enough room for the 1-bit + 64-bit length). */
    unsigned char pad[128];  /* at most two blocks */
    int remaining = len - offset;

    /* Copy leftover bytes */
    for (int i = 0; i < remaining; i++) {
        pad[i] = data[offset + i];
    }

    /* Append the 0x80 byte (bit '1' followed by seven '0' bits) */
    pad[remaining] = 0x80;
    int pos = remaining + 1;

    /* If there is not enough room in this 64-byte block for the 8-byte
     * length field, zero-fill this block and process it, then start a
     * fresh padding block. */
    if (pos > 56) {
        /* Zero-fill remainder of this block */
        while (pos < 64) pad[pos++] = 0;
        sha256_transform(state, pad);
        /* Start a new block */
        pos = 0;
        for (int i = 0; i < 64; i++) pad[i] = 0;
    }

    /* Zero-fill up to byte 56 */
    while (pos < 56) pad[pos++] = 0;

    /* Append the original message length in bits as a 64-bit big-endian value.
     * len is in bytes, so bit length = len * 8. */
    uint64_t bits = (uint64_t)len * 8;
    pad[56] = (unsigned char)(bits >> 56);
    pad[57] = (unsigned char)(bits >> 48);
    pad[58] = (unsigned char)(bits >> 40);
    pad[59] = (unsigned char)(bits >> 32);
    pad[60] = (unsigned char)(bits >> 24);
    pad[61] = (unsigned char)(bits >> 16);
    pad[62] = (unsigned char)(bits >>  8);
    pad[63] = (unsigned char)(bits >>  0);

    sha256_transform(state, pad);

    /* Produce the final 32-byte digest (big-endian) */
    for (int i = 0; i < 8; i++) {
        out[i * 4    ] = (unsigned char)(state[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(state[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(state[i] >>  8);
        out[i * 4 + 3] = (unsigned char)(state[i]      );
    }
}

/* Convert a 32-byte hash to a 64-character lowercase hex string */
__device__ void to_hex(const unsigned char *hash, char *out) {
    const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2]     = hex[hash[i] >> 4];
        out[i * 2 + 1] = hex[hash[i] & 0xf];
    }
    out[64] = '\0';
}

/* Parse the first 14 hex characters of a hash as an integer.
 * This mirrors block_get_difficulty() which reads the first 14 hex digits
 * and interprets them as a single integer for difficulty comparison. */
__device__ int64_t parse_hex14(const char *hex) {
    int64_t val = 0;
    for (int i = 0; i < 14; i++) {
        char c = hex[i];
        int d;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else
            d = 0;
        val = val * 16 + d;
    }
    return val;
}

/* Format an int64_t as a decimal string into buf.
 * Returns the number of characters written (not counting any terminator).
 * The output is NOT null-terminated (caller may append more data). */
__device__ int format_nonce(int64_t val, char *buf) {
    if (val == 0) {
        buf[0] = '0';
        return 1;
    }

    int negative = 0;
    uint64_t uval;
    if (val < 0) {
        negative = 1;
        uval = (uint64_t)(-(val + 1)) + 1;
    } else {
        uval = (uint64_t)val;
    }

    /* Extract digits in reverse */
    char tmp[20];
    int n = 0;
    while (uval > 0) {
        tmp[n++] = '0' + (char)(uval % 10);
        uval /= 10;
    }

    int pos = 0;
    if (negative) {
        buf[pos++] = '-';
    }
    for (int i = n - 1; i >= 0; i--) {
        buf[pos++] = tmp[i];
    }
    return pos;
}

/* ---------------------------------------------------------------------------
 * Mining kernel (pre-computed state + shared memory approach)
 *
 * The host pre-processes the prefix through SHA-256, feeding all complete
 * 64-byte blocks. It passes:
 *   - mid_state[8]:  SHA-256 state after processing complete blocks
 *   - tail:          remaining bytes of prefix (< 64 bytes)
 *   - tail_len:      length of tail
 *   - total_prefix_len: total length of prefix (for final bit-length calc)
 *
 * Each thread gets a 128-byte section of SHARED memory (not local/stack)
 * for the working buffer. This avoids an NVCC optimizer bug on Blackwell
 * GPUs where local memory arrays produce incorrect SHA-256 results when
 * multiple threads run concurrently.
 * ------------------------------------------------------------------------- */
#define MINE_TPB 256
#define MINE_BLK_SZ 128

__global__ void mine_kernel(const uint32_t *mid_state, const unsigned char *tail, int tail_len,
                            int total_prefix_len,
                            int64_t start_nonce, int64_t nonce_count, int64_t difficulty,
                            int *found, int64_t *result_nonce, char *result_hash) {
    /* Per-thread working buffer in shared memory */
    __shared__ unsigned char s_blk[MINE_TPB * MINE_BLK_SZ];
    unsigned char *blk = s_blk + threadIdx.x * MINE_BLK_SZ;

    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    int64_t nonce = start_nonce + (int64_t)idx;

    /* Early exit if out of range or another thread already found a solution */
    if ((int64_t)idx >= nonce_count) return;
    if (*found) return;

    /* Read tail from device global memory into shared buffer */
    for (int i = 0; i < tail_len; i++)
        blk[i] = tail[i];

    /* Append nonce decimal string */
    int nonce_len = format_nonce(nonce, (char *)blk + tail_len);
    int data_len = tail_len + nonce_len;
    int total_len = total_prefix_len + nonce_len;

    /* Copy mid state to registers */
    uint32_t state[8];
    for (int i = 0; i < 8; i++) state[i] = mid_state[i];

    /* Process any complete 64-byte block */
    if (data_len >= 64) {
        sha256_transform(state, blk);
        int rem = data_len - 64;
        for (int i = 0; i < rem; i++)
            blk[i] = blk[64 + i];
        data_len = rem;
    }

    /* MD padding in-place */
    blk[data_len] = 0x80;
    int pos = data_len + 1;
    if (pos > 56) {
        while (pos < 64) blk[pos++] = 0;
        sha256_transform(state, blk);
        pos = 0;
        for (int i = 0; i < 64; i++) blk[i] = 0;
    }
    while (pos < 56) blk[pos++] = 0;

    uint64_t bits = (uint64_t)total_len * 8;
    blk[56] = (unsigned char)(bits >> 56);
    blk[57] = (unsigned char)(bits >> 48);
    blk[58] = (unsigned char)(bits >> 40);
    blk[59] = (unsigned char)(bits >> 32);
    blk[60] = (unsigned char)(bits >> 24);
    blk[61] = (unsigned char)(bits >> 16);
    blk[62] = (unsigned char)(bits >> 8);
    blk[63] = (unsigned char)(bits);
    sha256_transform(state, blk);

    /* Check first 7 bytes (14 hex chars) against difficulty.
     * Reconstructed from the first two 32-bit state words. */
    int64_t diff = 0;
    diff |= (int64_t)((unsigned char)(state[0] >> 24)) << 48;
    diff |= (int64_t)((unsigned char)(state[0] >> 16)) << 40;
    diff |= (int64_t)((unsigned char)(state[0] >> 8))  << 32;
    diff |= (int64_t)((unsigned char)(state[0]))        << 24;
    diff |= (int64_t)((unsigned char)(state[1] >> 24)) << 16;
    diff |= (int64_t)((unsigned char)(state[1] >> 16)) << 8;
    diff |= (int64_t)((unsigned char)(state[1] >> 8));

    if (diff < difficulty) {
        int old = atomicExch(found, 1);
        if (old == 0) {
            *result_nonce = nonce;
            /* Produce full hex hash for the result */
            unsigned char full_hash[32];
            for (int i = 0; i < 8; i++) {
                full_hash[i*4]   = (unsigned char)(state[i] >> 24);
                full_hash[i*4+1] = (unsigned char)(state[i] >> 16);
                full_hash[i*4+2] = (unsigned char)(state[i] >> 8);
                full_hash[i*4+3] = (unsigned char)(state[i]);
            }
            to_hex(full_hash, result_hash);
        }
    }
}

/* ---------------------------------------------------------------------------
 * Host-side functions
 * ------------------------------------------------------------------------- */

int gpu_available(void) {
    int count = 0;
    cudaError_t err = cudaGetDeviceCount(&count);
    if (err != cudaSuccess) return 0;
    return count > 0;
}

int gpu_device_count(void) {
    int count = 0;
    cudaError_t err = cudaGetDeviceCount(&count);
    if (err != cudaSuccess) return 0;
    return count;
}

/* Host-side SHA-256 helper: process one 64-byte block into state */
static void host_sha256_transform(uint32_t state[8], const unsigned char block[64]) {
    static const uint32_t hk[64] = {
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
    uint32_t W[64];
    for (int i = 0; i < 16; i++)
        W[i] = ((uint32_t)block[i*4] << 24) | ((uint32_t)block[i*4+1] << 16)
             | ((uint32_t)block[i*4+2] << 8) | ((uint32_t)block[i*4+3]);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ((W[i-15]>>7)|(W[i-15]<<25)) ^ ((W[i-15]>>18)|(W[i-15]<<14)) ^ (W[i-15]>>3);
        uint32_t s1 = ((W[i-2]>>17)|(W[i-2]<<15)) ^ ((W[i-2]>>19)|(W[i-2]<<13)) ^ (W[i-2]>>10);
        W[i] = s1 + W[i-7] + s0 + W[i-16];
    }
    uint32_t a=state[0],b=state[1],c=state[2],d=state[3],
             e=state[4],f=state[5],g=state[6],h=state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ((e>>6)|(e<<26)) ^ ((e>>11)|(e<<21)) ^ ((e>>25)|(e<<7));
        uint32_t t1 = h + S1 + ((e&f)^(~e&g)) + hk[i] + W[i];
        uint32_t S0 = ((a>>2)|(a<<30)) ^ ((a>>13)|(a<<19)) ^ ((a>>22)|(a<<10));
        uint32_t t2 = S0 + ((a&b)^(a&c)^(b&c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

int gpu_mine_batch(int device_id,
                   const char *prefix, int prefix_len,
                   int64_t start_nonce, int64_t nonce_count,
                   int64_t difficulty,
                   int64_t *out_nonce, char *out_hash) {
    cudaSetDevice(device_id);

    /* Pre-compute SHA-256 intermediate state on the host:
     * process all complete 64-byte blocks of the prefix. */
    uint32_t mid_state[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    int offset = 0;
    while (offset + 64 <= prefix_len) {
        host_sha256_transform(mid_state, (const unsigned char *)prefix + offset);
        offset += 64;
    }
    int tail_len = prefix_len - offset;
    const unsigned char *tail = (const unsigned char *)prefix + offset;

    /* Allocate device memory */
    uint32_t *d_mid_state = NULL;
    unsigned char *d_tail = NULL;
    int *d_found = NULL;
    int64_t *d_nonce = NULL;
    char *d_hash = NULL;

    cudaError_t err;

    err = cudaMalloc(&d_mid_state, 8 * sizeof(uint32_t));
    if (err != cudaSuccess) return 0;
    err = cudaMalloc(&d_tail, tail_len > 0 ? tail_len : 1);
    if (err != cudaSuccess) { cudaFree(d_mid_state); return 0; }
    err = cudaMalloc(&d_found, sizeof(int));
    if (err != cudaSuccess) { cudaFree(d_mid_state); cudaFree(d_tail); return 0; }
    err = cudaMalloc(&d_nonce, sizeof(int64_t));
    if (err != cudaSuccess) { cudaFree(d_mid_state); cudaFree(d_tail); cudaFree(d_found); return 0; }
    err = cudaMalloc(&d_hash, 65);
    if (err != cudaSuccess) { cudaFree(d_mid_state); cudaFree(d_tail); cudaFree(d_found); cudaFree(d_nonce); return 0; }

    /* Copy data to device */
    cudaMemcpy(d_mid_state, mid_state, 8 * sizeof(uint32_t), cudaMemcpyHostToDevice);
    if (tail_len > 0)
        cudaMemcpy(d_tail, tail, tail_len, cudaMemcpyHostToDevice);

    /* Initialize found flag to 0 */
    int zero = 0;
    cudaMemcpy(d_found, &zero, sizeof(int), cudaMemcpyHostToDevice);

    /* Launch kernel with enough blocks to saturate the GPU.
     * RTX 5090 has 170 SMs — we want many blocks per SM for full occupancy.
     * MINE_TPB must match the shared memory layout in the kernel. */
    int64_t total_threads = nonce_count;
    int num_blocks = (int)((total_threads + MINE_TPB - 1) / MINE_TPB);
    if (num_blocks > 16384) num_blocks = 16384;

    mine_kernel<<<num_blocks, MINE_TPB>>>(
        d_mid_state, d_tail, tail_len, prefix_len,
        start_nonce, nonce_count, difficulty,
        d_found, d_nonce, d_hash);

    err = cudaGetLastError();
    if (err != cudaSuccess) {
        fprintf(stderr, "gpu_mine_batch: kernel launch error: %s\n",
                cudaGetErrorString(err));
        cudaFree(d_mid_state);
        cudaFree(d_tail);
        cudaFree(d_found);
        cudaFree(d_nonce);
        cudaFree(d_hash);
        return 0;
    }

    err = cudaDeviceSynchronize();
    if (err != cudaSuccess) {
        fprintf(stderr, "gpu_mine_batch: kernel execution failed: %s\n",
                cudaGetErrorString(err));
        cudaFree(d_mid_state);
        cudaFree(d_tail);
        cudaFree(d_found);
        cudaFree(d_nonce);
        cudaFree(d_hash);
        return 0;
    }

    /* Read back results */
    int found = 0;
    cudaMemcpy(&found, d_found, sizeof(int), cudaMemcpyDeviceToHost);

    if (found) {
        cudaMemcpy(out_nonce, d_nonce, sizeof(int64_t), cudaMemcpyDeviceToHost);
        cudaMemcpy(out_hash, d_hash, 65, cudaMemcpyDeviceToHost);
    }

    /* Cleanup */
    cudaFree(d_mid_state);
    cudaFree(d_tail);
    cudaFree(d_found);
    cudaFree(d_nonce);
    cudaFree(d_hash);

    return found;
}

#endif /* ERRATA_CUDA_ENABLED */
