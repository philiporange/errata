#include "crypto/crypto_eddsa.h"
#include "crypto/ed25519/ed25519.h"
#include "crypto/ed25519/sha512.h"
#include "crypto/ed25519/ge.h"
#include "config.h"
#include <openssl/evp.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

void hex_encode(const unsigned char *data, size_t len, char *out) {
    for (size_t i = 0; i < len; i++)
        sprintf(out + i * 2, "%02x", data[i]);
    out[len * 2] = '\0';
}

size_t hex_decode(const char *hex, unsigned char *out, size_t out_max) {
    size_t hex_len = strlen(hex);
    size_t byte_len = hex_len / 2;
    if (byte_len > out_max) byte_len = out_max;
    for (size_t i = 0; i < byte_len; i++) {
        unsigned int val;
        char tmp[3] = { hex[i*2], hex[i*2+1], '\0' };
        sscanf(tmp, "%02x", &val);
        out[i] = (unsigned char)val;
    }
    return byte_len;
}

/*
 * Expand an arbitrary-length secret into the 64-byte "private_key" format
 * expected by the orlp/ed25519 library.
 *
 * The JS elliptic library does:
 *   expanded = SHA-512(secret_bytes)  // secret can be any length
 *   scalar = expanded[0:32] clamped:  a[0]&=248, a[31]&=127, a[31]|=64
 *   prefix = expanded[32:64]
 *
 * The orlp library's "private_key" is exactly this 64-byte expanded form.
 */
static void expand_secret_to_private_key(const unsigned char *secret, size_t secret_len,
                                          unsigned char *private_key_64) {
    sha512(secret, secret_len, private_key_64);
    private_key_64[0] &= 248;
    private_key_64[31] &= 63;   /* Note: orlp uses &=63, JS elliptic uses &=127 then |=64 — equivalent */
    private_key_64[31] |= 64;
}

void eddsa_generate_secret(const char *password, char *out_hex) {
    unsigned char key[PBKDF2_KEY_LENGTH];
    PKCS5_PBKDF2_HMAC(password, (int)strlen(password),
                       (const unsigned char *)PBKDF2_SALT, (int)strlen(PBKDF2_SALT),
                       PBKDF2_ITERATIONS, EVP_sha512(),
                       PBKDF2_KEY_LENGTH, key);
    hex_encode(key, PBKDF2_KEY_LENGTH, out_hex);
}

void eddsa_generate_keypair(const char *secret_hex, char *out_public_hex) {
    size_t hex_len = strlen(secret_hex);
    size_t byte_len = hex_len / 2;
    unsigned char *secret_bytes = malloc(byte_len);
    hex_decode(secret_hex, secret_bytes, byte_len);

    /* Expand secret to 64-byte private key */
    unsigned char private_key[64];
    expand_secret_to_private_key(secret_bytes, byte_len, private_key);

    /* Derive public key from the clamped scalar */
    unsigned char public_key[32];
    ge_p3 A;
    ge_scalarmult_base(&A, private_key);
    ge_p3_tobytes(public_key, &A);

    hex_encode(public_key, 32, out_public_hex);
    free(secret_bytes);
}

void eddsa_sign_hash(const char *secret_hex, const char *message_hash_hex, char *out_sig_hex) {
    size_t secret_hex_len = strlen(secret_hex);
    size_t secret_byte_len = secret_hex_len / 2;
    unsigned char *secret_bytes = malloc(secret_byte_len);
    hex_decode(secret_hex, secret_bytes, secret_byte_len);

    /* Expand to 64-byte private key */
    unsigned char private_key[64];
    expand_secret_to_private_key(secret_bytes, secret_byte_len, private_key);

    /* Derive public key */
    unsigned char public_key[32];
    ge_p3 A;
    ge_scalarmult_base(&A, private_key);
    ge_p3_tobytes(public_key, &A);

    /* The JS elliptic library's parseBytes converts hex to binary before signing */
    size_t msg_hex_len = strlen(message_hash_hex);
    size_t msg_byte_len = msg_hex_len / 2;
    unsigned char *msg_bytes = malloc(msg_byte_len);
    hex_decode(message_hash_hex, msg_bytes, msg_byte_len);

    unsigned char signature[64];
    ed25519_sign(signature, msg_bytes, msg_byte_len,
                 public_key, private_key);
    free(msg_bytes);

    hex_encode(signature, 64, out_sig_hex);
    free(secret_bytes);
}

int eddsa_verify_signature(const char *public_key_hex, const char *signature_hex,
                           const char *message_hash_hex) {
    unsigned char public_key[32];
    hex_decode(public_key_hex, public_key, 32);

    unsigned char signature[64];
    hex_decode(signature_hex, signature, 64);

    /* The JS elliptic library's parseBytes converts hex to binary before verifying */
    size_t msg_hex_len = strlen(message_hash_hex);
    size_t msg_byte_len = msg_hex_len / 2;
    unsigned char *msg_bytes = malloc(msg_byte_len);
    hex_decode(message_hash_hex, msg_bytes, msg_byte_len);

    int result = ed25519_verify(signature, msg_bytes, msg_byte_len, public_key);
    free(msg_bytes);
    return result;
}
