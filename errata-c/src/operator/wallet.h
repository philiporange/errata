#ifndef ERRATA_WALLET_H
#define ERRATA_WALLET_H

#include "cJSON.h"

typedef struct {
    int index;
    char *secretKey;   /* hex string (1024 chars) */
    char *publicKey;   /* hex string (64 chars) */
} KeyPair;

typedef struct {
    char id[65];           /* random 64-char hex */
    char passwordHash[65]; /* SHA256(password) */
    char *secret;          /* 1024-char hex from PBKDF2 (NULL until first address generated) */
    KeyPair *keyPairs;
    int num_keypairs;
    int keypairs_cap;
} Wallet;

/* Create a wallet from a plaintext password (hashes it) */
Wallet *wallet_from_password(const char *password);

/* Create a wallet from an already-hashed password */
Wallet *wallet_from_hash(const char *passwordHash);

/* Deserialize a wallet from cJSON */
Wallet *wallet_from_json(const cJSON *json);

/* Serialize a wallet to cJSON */
cJSON *wallet_to_json(const Wallet *w);

/* Generate a new address (keypair). Returns publicKey pointer (do not free). */
char *wallet_generate_address(Wallet *w);

/* Look up secretKey by public key (address). Returns NULL if not found. */
const char *wallet_get_secret_by_address(const Wallet *w, const char *address);

/* Look up publicKey by keypair index. Returns NULL if not found. */
const char *wallet_get_address_by_index(const Wallet *w, int index);

/* Get all addresses. Caller must free the returned array (but not the strings). */
char **wallet_get_addresses(const Wallet *w, int *count);

/* Free wallet and all owned memory */
void wallet_free(Wallet *w);

#endif
