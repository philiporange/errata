#include "crypto/crypto_util.h"
#include <openssl/sha.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <inttypes.h>

void crypto_sha256_hex(const char *input, size_t input_len, char *out_hex) {
    unsigned char hash[SHA256_DIGEST_LENGTH];
    SHA256((const unsigned char *)input, input_len, hash);
    for (int i = 0; i < SHA256_DIGEST_LENGTH; i++)
        sprintf(out_hex + i * 2, "%02x", hash[i]);
    out_hex[64] = '\0';
}

void crypto_sha512_raw(const unsigned char *input, size_t input_len, unsigned char *out) {
    SHA512(input, input_len, out);
}

void crypto_random_id(char *out, int hex_len) {
    int byte_len = hex_len / 2;
    unsigned char *buf = malloc(byte_len);
    RAND_bytes(buf, byte_len);
    for (int i = 0; i < byte_len; i++)
        sprintf(out + i * 2, "%02x", buf[i]);
    out[hex_len] = '\0';
    free(buf);
}

void format_js_number(double val, char *buf, size_t size) {
    /* Match JavaScript's Number.prototype.toString() behavior */
    if (val == floor(val) && fabs(val) < 1e15) {
        snprintf(buf, size, "%" PRId64, (int64_t)val);
    } else {
        /* Find shortest decimal representation that round-trips */
        for (int prec = 1; prec <= 21; prec++) {
            snprintf(buf, size, "%.*g", prec, val);
            if (strtod(buf, NULL) == val) return;
        }
    }
}

void format_int64(int64_t val, char *buf, size_t size) {
    snprintf(buf, size, "%" PRId64, val);
}
