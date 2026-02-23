#include "operator/wallet.h"
#include "crypto/crypto_util.h"
#include "crypto/crypto_eddsa.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>

#define KEYPAIRS_INITIAL_CAP 4

/* ---------------------------------------------------------------------------
 * wallet_from_password
 * Create a new wallet: random id, passwordHash = SHA256(password), no secret.
 * ------------------------------------------------------------------------- */
Wallet *wallet_from_password(const char *password) {
    Wallet *w = calloc(1, sizeof(Wallet));
    if (!w) return NULL;

    crypto_random_id(w->id, 64);
    crypto_sha256_hex(password, strlen(password), w->passwordHash);

    w->secret = NULL;
    w->keyPairs = NULL;
    w->num_keypairs = 0;
    w->keypairs_cap = 0;

    return w;
}

/* ---------------------------------------------------------------------------
 * wallet_from_hash
 * Create a new wallet from an already-computed password hash.
 * ------------------------------------------------------------------------- */
Wallet *wallet_from_hash(const char *passwordHash) {
    Wallet *w = calloc(1, sizeof(Wallet));
    if (!w) return NULL;

    crypto_random_id(w->id, 64);
    strncpy(w->passwordHash, passwordHash, sizeof(w->passwordHash) - 1);
    w->passwordHash[sizeof(w->passwordHash) - 1] = '\0';

    w->secret = NULL;
    w->keyPairs = NULL;
    w->num_keypairs = 0;
    w->keypairs_cap = 0;

    return w;
}

/* ---------------------------------------------------------------------------
 * wallet_from_json
 * Deserialize a wallet from a cJSON object.
 * Expected keys: id, passwordHash, secret (string or null), keyPairs (array).
 * Each keyPair: { index, secretKey, publicKey }.
 * ------------------------------------------------------------------------- */
Wallet *wallet_from_json(const cJSON *json) {
    if (!json) return NULL;

    Wallet *w = calloc(1, sizeof(Wallet));
    if (!w) return NULL;

    /* id */
    cJSON *j_id = cJSON_GetObjectItem(json, "id");
    if (j_id && cJSON_IsString(j_id)) {
        strncpy(w->id, j_id->valuestring, sizeof(w->id) - 1);
        w->id[sizeof(w->id) - 1] = '\0';
    }

    /* passwordHash */
    cJSON *j_ph = cJSON_GetObjectItem(json, "passwordHash");
    if (j_ph && cJSON_IsString(j_ph)) {
        strncpy(w->passwordHash, j_ph->valuestring, sizeof(w->passwordHash) - 1);
        w->passwordHash[sizeof(w->passwordHash) - 1] = '\0';
    }

    /* secret (may be null) */
    cJSON *j_secret = cJSON_GetObjectItem(json, "secret");
    if (j_secret && cJSON_IsString(j_secret)) {
        w->secret = strdup(j_secret->valuestring);
    } else {
        w->secret = NULL;
    }

    /* keyPairs */
    cJSON *j_kps = cJSON_GetObjectItem(json, "keyPairs");
    if (j_kps && cJSON_IsArray(j_kps)) {
        int n = cJSON_GetArraySize(j_kps);
        w->num_keypairs = n;
        w->keypairs_cap = (n > KEYPAIRS_INITIAL_CAP) ? n : KEYPAIRS_INITIAL_CAP;
        w->keyPairs = calloc(w->keypairs_cap, sizeof(KeyPair));

        for (int i = 0; i < n; i++) {
            cJSON *item = cJSON_GetArrayItem(j_kps, i);
            KeyPair *kp = &w->keyPairs[i];

            cJSON *j_idx = cJSON_GetObjectItem(item, "index");
            if (j_idx && cJSON_IsNumber(j_idx))
                kp->index = j_idx->valueint;

            cJSON *j_sk = cJSON_GetObjectItem(item, "secretKey");
            if (j_sk && cJSON_IsString(j_sk))
                kp->secretKey = strdup(j_sk->valuestring);
            else
                kp->secretKey = strdup("");

            cJSON *j_pk = cJSON_GetObjectItem(item, "publicKey");
            if (j_pk && cJSON_IsString(j_pk))
                kp->publicKey = strdup(j_pk->valuestring);
            else
                kp->publicKey = strdup("");
        }
    }

    return w;
}

/* ---------------------------------------------------------------------------
 * wallet_to_json
 * Serialize a wallet to cJSON.
 * ------------------------------------------------------------------------- */
cJSON *wallet_to_json(const Wallet *w) {
    if (!w) return NULL;

    cJSON *obj = cJSON_CreateObject();

    cJSON_AddStringToObject(obj, "id", w->id);
    cJSON_AddStringToObject(obj, "passwordHash", w->passwordHash);

    if (w->secret) {
        cJSON_AddStringToObject(obj, "secret", w->secret);
    } else {
        cJSON_AddNullToObject(obj, "secret");
    }

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < w->num_keypairs; i++) {
        const KeyPair *kp = &w->keyPairs[i];
        cJSON *kp_obj = cJSON_CreateObject();
        cJSON_AddNumberToObject(kp_obj, "index", kp->index);
        cJSON_AddStringToObject(kp_obj, "secretKey", kp->secretKey ? kp->secretKey : "");
        cJSON_AddStringToObject(kp_obj, "publicKey", kp->publicKey ? kp->publicKey : "");
        cJSON_AddItemToArray(arr, kp_obj);
    }
    cJSON_AddItemToObject(obj, "keyPairs", arr);

    return obj;
}

/* ---------------------------------------------------------------------------
 * wallet_generate_address
 * Generate a new keypair and return the public key.
 *
 * - If secret is NULL, derive it via PBKDF2(passwordHash).
 * - First keypair: use wallet->secret as the Ed25519 secret.
 * - Subsequent: derive new secret from previous keypair's secretKey via PBKDF2.
 * - Create Ed25519 keypair, store {index, secretKey, publicKey}.
 * - Return publicKey (pointer into the keypair; do not free).
 * ------------------------------------------------------------------------- */
char *wallet_generate_address(Wallet *w) {
    if (!w) return NULL;

    /* Generate the wallet secret on first use */
    if (w->secret == NULL) {
        w->secret = malloc(1025);
        eddsa_generate_secret(w->passwordHash, w->secret);
    }

    /* Determine the seed for this keypair */
    char *seed;
    int free_seed = 0;

    if (w->num_keypairs == 0) {
        /* First keypair: use the wallet secret directly */
        seed = w->secret;
    } else {
        /* Subsequent: derive new secret from previous keypair's secretKey */
        seed = malloc(1025);
        free_seed = 1;
        eddsa_generate_secret(w->keyPairs[w->num_keypairs - 1].secretKey, seed);
    }

    /* Generate Ed25519 public key from the seed */
    char *publicKey = malloc(65);
    eddsa_generate_keypair(seed, publicKey);

    /* Build the keypair */
    KeyPair kp;
    kp.index = w->num_keypairs + 1;
    kp.secretKey = strdup(seed);
    kp.publicKey = publicKey;

    if (free_seed)
        free(seed);

    /* Grow array if needed */
    if (w->num_keypairs >= w->keypairs_cap) {
        int new_cap = (w->keypairs_cap == 0) ? KEYPAIRS_INITIAL_CAP : w->keypairs_cap * 2;
        KeyPair *tmp = realloc(w->keyPairs, new_cap * sizeof(KeyPair));
        if (!tmp) {
            free(kp.secretKey);
            free(kp.publicKey);
            return NULL;
        }
        w->keyPairs = tmp;
        w->keypairs_cap = new_cap;
    }

    w->keyPairs[w->num_keypairs] = kp;
    w->num_keypairs++;

    return w->keyPairs[w->num_keypairs - 1].publicKey;
}

/* ---------------------------------------------------------------------------
 * wallet_get_secret_by_address
 * Find the secretKey for a given public key (address).
 * ------------------------------------------------------------------------- */
const char *wallet_get_secret_by_address(const Wallet *w, const char *address) {
    if (!w || !address) return NULL;
    for (int i = 0; i < w->num_keypairs; i++) {
        if (w->keyPairs[i].publicKey && strcmp(w->keyPairs[i].publicKey, address) == 0)
            return w->keyPairs[i].secretKey;
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * wallet_get_address_by_index
 * Find the publicKey for a given keypair index.
 * ------------------------------------------------------------------------- */
const char *wallet_get_address_by_index(const Wallet *w, int index) {
    if (!w) return NULL;
    for (int i = 0; i < w->num_keypairs; i++) {
        if (w->keyPairs[i].index == index)
            return w->keyPairs[i].publicKey;
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * wallet_get_addresses
 * Return an array of all public keys. Caller frees the array, not the strings.
 * ------------------------------------------------------------------------- */
char **wallet_get_addresses(const Wallet *w, int *count) {
    if (!w) {
        if (count) *count = 0;
        return NULL;
    }
    if (count) *count = w->num_keypairs;
    if (w->num_keypairs == 0) return NULL;

    char **addrs = malloc(w->num_keypairs * sizeof(char *));
    for (int i = 0; i < w->num_keypairs; i++)
        addrs[i] = w->keyPairs[i].publicKey;
    return addrs;
}

/* ---------------------------------------------------------------------------
 * wallet_free
 * Free the wallet and all owned memory.
 * ------------------------------------------------------------------------- */
void wallet_free(Wallet *w) {
    if (!w) return;

    free(w->secret);

    for (int i = 0; i < w->num_keypairs; i++) {
        free(w->keyPairs[i].secretKey);
        free(w->keyPairs[i].publicKey);
    }
    free(w->keyPairs);

    free(w);
}
