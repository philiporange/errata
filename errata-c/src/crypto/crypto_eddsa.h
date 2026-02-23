#ifndef ERRATA_CRYPTO_EDDSA_H
#define ERRATA_CRYPTO_EDDSA_H

#include <stddef.h>

/*
 * Generate a 512-byte secret from a password hash using PBKDF2-HMAC-SHA512.
 * Output: hex string of 1024 chars + NUL.
 * out_hex must be at least 1025 bytes.
 */
void eddsa_generate_secret(const char *password, char *out_hex);

/*
 * Generate an Ed25519 key pair from a hex-encoded secret string.
 * secret_hex: hex string (any length, typically 1024 chars = 512 bytes)
 * out_public_hex: 64-char hex string + NUL (33 bytes min)
 * out_secret_hex: copy of the raw secret bytes as hex (same as input)
 */
void eddsa_generate_keypair(const char *secret_hex, char *out_public_hex);

/*
 * Sign a message hash (hex string) with a secret key (hex string).
 * Returns signature as 128-char hex string + NUL.
 * out_sig_hex must be at least 129 bytes.
 */
void eddsa_sign_hash(const char *secret_hex, const char *message_hash_hex, char *out_sig_hex);

/*
 * Verify a signature.
 * public_key_hex: 64-char hex public key
 * signature_hex: 128-char hex signature
 * message_hash_hex: hex-encoded message hash
 * Returns 1 if valid, 0 if invalid.
 */
int eddsa_verify_signature(const char *public_key_hex, const char *signature_hex,
                           const char *message_hash_hex);

/* Hex encode/decode utilities */
void hex_encode(const unsigned char *data, size_t len, char *out);
size_t hex_decode(const char *hex, unsigned char *out, size_t out_max);

#endif
