#ifndef ERRATA_CRYPTO_UTIL_H
#define ERRATA_CRYPTO_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* SHA-256 hash of a string, output as lowercase hex (65 bytes incl NUL) */
void crypto_sha256_hex(const char *input, size_t input_len, char *out_hex);

/* SHA-512 hash, output as raw bytes (64 bytes) */
void crypto_sha512_raw(const unsigned char *input, size_t input_len, unsigned char *out);

/* Generate random hex string of given length (must be even). Caller provides buffer of len+1 */
void crypto_random_id(char *out, int hex_len);

/* Format a JS-compatible number string from a double */
void format_js_number(double val, char *buf, size_t size);

/* Format an int64_t as decimal string */
void format_int64(int64_t val, char *buf, size_t size);

#endif
