#include "operator/operator.h"
#include "operator/tx_builder.h"
#include "crypto/crypto_util.h"
#include "util/db.h"
#include "util/log.h"
#include "config.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define WALLETS_INITIAL_CAP 8

/* ---------------------------------------------------------------------------
 * Internal: save all wallets to disk
 * ------------------------------------------------------------------------- */
static void operator_save_wallets(const Operator *op) {
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < op->num_wallets; i++) {
        cJSON *w_json = wallet_to_json(op->wallets[i]);
        cJSON_AddItemToArray(arr, w_json);
    }
    char *str = cJSON_PrintUnformatted(arr);
    db_write(op->wallets_path, str);
    free(str);
    cJSON_Delete(arr);
}

/* ---------------------------------------------------------------------------
 * Internal: load wallets from disk
 * ------------------------------------------------------------------------- */
static void operator_load_wallets(Operator *op) {
    cJSON *arr = db_read(op->wallets_path);
    if (!arr || !cJSON_IsArray(arr)) {
        if (arr) cJSON_Delete(arr);
        return;
    }

    int n = cJSON_GetArraySize(arr);
    for (int i = 0; i < n; i++) {
        cJSON *item = cJSON_GetArrayItem(arr, i);
        Wallet *w = wallet_from_json(item);
        if (!w) continue;

        /* Grow array if needed */
        if (op->num_wallets >= op->wallets_cap) {
            int new_cap = op->wallets_cap * 2;
            Wallet **tmp = realloc(op->wallets, new_cap * sizeof(Wallet *));
            if (!tmp) {
                wallet_free(w);
                continue;
            }
            op->wallets = tmp;
            op->wallets_cap = new_cap;
        }

        op->wallets[op->num_wallets++] = w;
    }

    cJSON_Delete(arr);
}

/* ---------------------------------------------------------------------------
 * operator_create
 * Create an operator. Loads wallets from data/{db_name}/wallets.json.
 * ------------------------------------------------------------------------- */
Operator *operator_create(const char *db_name, Blockchain *bc) {
    Operator *op = calloc(1, sizeof(Operator));
    if (!op) return NULL;

    op->blockchain = bc;
    snprintf(op->wallets_path, sizeof(op->wallets_path),
             "data/%s/wallets.json", db_name);

    op->wallets_cap = WALLETS_INITIAL_CAP;
    op->wallets = calloc(op->wallets_cap, sizeof(Wallet *));
    op->num_wallets = 0;

    operator_load_wallets(op);

    LOG_INFO("Operator loaded %d wallet(s) from %s", op->num_wallets, op->wallets_path);

    return op;
}

/* ---------------------------------------------------------------------------
 * operator_free
 * Free the operator and all owned wallets.
 * ------------------------------------------------------------------------- */
void operator_free(Operator *op) {
    if (!op) return;

    for (int i = 0; i < op->num_wallets; i++)
        wallet_free(op->wallets[i]);
    free(op->wallets);

    free(op);
}

/* ---------------------------------------------------------------------------
 * operator_create_wallet
 * Create a new wallet from a password, add it, and save.
 * Returns pointer into op->wallets (do not free separately).
 * ------------------------------------------------------------------------- */
Wallet *operator_create_wallet(Operator *op, const char *password) {
    if (!op || !password) return NULL;

    Wallet *w = wallet_from_password(password);
    if (!w) return NULL;

    /* Grow array if needed */
    if (op->num_wallets >= op->wallets_cap) {
        int new_cap = op->wallets_cap * 2;
        Wallet **tmp = realloc(op->wallets, new_cap * sizeof(Wallet *));
        if (!tmp) {
            wallet_free(w);
            return NULL;
        }
        op->wallets = tmp;
        op->wallets_cap = new_cap;
    }

    op->wallets[op->num_wallets++] = w;
    operator_save_wallets(op);

    LOG_INFO("Created wallet %s", w->id);
    return w;
}

/* ---------------------------------------------------------------------------
 * operator_get_wallets
 * Return the array of wallet pointers and count.
 * ------------------------------------------------------------------------- */
Wallet **operator_get_wallets(Operator *op, int *count) {
    if (!op) {
        if (count) *count = 0;
        return NULL;
    }
    if (count) *count = op->num_wallets;
    return op->wallets;
}

/* ---------------------------------------------------------------------------
 * operator_get_wallet_by_id
 * Find a wallet by its id string. Returns NULL if not found.
 * ------------------------------------------------------------------------- */
Wallet *operator_get_wallet_by_id(Operator *op, const char *walletId) {
    if (!op || !walletId) return NULL;
    for (int i = 0; i < op->num_wallets; i++) {
        if (strcmp(op->wallets[i]->id, walletId) == 0)
            return op->wallets[i];
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * operator_check_wallet_password
 * Check if the provided passwordHash matches the wallet's stored hash.
 * Returns 1 on match, 0 otherwise (including wallet not found).
 * ------------------------------------------------------------------------- */
int operator_check_wallet_password(Operator *op, const char *walletId, const char *passwordHash) {
    Wallet *w = operator_get_wallet_by_id(op, walletId);
    if (!w) return 0;
    return (strcmp(w->passwordHash, passwordHash) == 0) ? 1 : 0;
}

/* ---------------------------------------------------------------------------
 * operator_generate_address
 * Generate a new address for a wallet and save.
 * Returns the publicKey (do not free), or NULL on error.
 * ------------------------------------------------------------------------- */
char *operator_generate_address(Operator *op, const char *walletId) {
    if (!op || !walletId) return NULL;

    Wallet *w = operator_get_wallet_by_id(op, walletId);
    if (!w) return NULL;

    char *address = wallet_generate_address(w);
    if (address)
        operator_save_wallets(op);

    return address;
}

/* ---------------------------------------------------------------------------
 * operator_get_addresses
 * Get all addresses for a wallet. Caller frees the array (not the strings).
 * Returns NULL if wallet not found.
 * ------------------------------------------------------------------------- */
char **operator_get_addresses(Operator *op, const char *walletId, int *count) {
    if (count) *count = 0;
    if (!op || !walletId) return NULL;

    Wallet *w = operator_get_wallet_by_id(op, walletId);
    if (!w) return NULL;

    return wallet_get_addresses(w, count);
}

/* ---------------------------------------------------------------------------
 * operator_get_balance
 * Sum the UTXO amounts for an address.
 * Returns the balance, or -1 if no UTXOs found.
 * ------------------------------------------------------------------------- */
int64_t operator_get_balance(Operator *op, const char *address) {
    if (!op || !address) return -1;

    int utxo_count = 0;
    UTXO *utxos = blockchain_get_unspent_for_address(op->blockchain, address, &utxo_count);

    if (!utxos || utxo_count == 0) {
        free(utxos);
        return -1;
    }

    int64_t balance = 0;
    for (int i = 0; i < utxo_count; i++)
        balance += utxos[i].amount;

    free(utxos);
    return balance;
}

/* ---------------------------------------------------------------------------
 * operator_create_pledge_tx
 * Build a pledge transaction using the TransactionBuilder.
 * Caller owns the returned Transaction.
 * ------------------------------------------------------------------------- */
Transaction *operator_create_pledge_tx(Operator *op, const char *walletId,
    const char *fromAddr, const char *goalId, const char *goalAddr,
    int64_t goalAmount, int64_t amount, const char *changeAddr)
{
    if (!op || !walletId || !fromAddr || !goalId || !goalAddr) return NULL;

    /* Get UTXOs for the sender address */
    int utxo_count = 0;
    UTXO *utxos = blockchain_get_unspent_for_address(op->blockchain, fromAddr, &utxo_count);
    if (!utxos || utxo_count == 0) {
        free(utxos);
        LOG_ERROR("No UTXOs found for address %.16s...", fromAddr);
        return NULL;
    }

    /* Find the wallet and secret key */
    Wallet *w = operator_get_wallet_by_id(op, walletId);
    if (!w) {
        free(utxos);
        LOG_ERROR("Wallet not found: %s", walletId);
        return NULL;
    }

    const char *secretKey = wallet_get_secret_by_address(w, fromAddr);
    if (!secretKey) {
        free(utxos);
        LOG_ERROR("Secret key not found for address %.16s... in wallet %s", fromAddr, walletId);
        return NULL;
    }

    /* Build the transaction */
    TxBuilder *tb = txbuilder_create();
    txbuilder_from(tb, utxos, utxo_count);
    txbuilder_to(tb, goalAddr, amount);
    txbuilder_change(tb, changeAddr ? changeAddr : fromAddr);
    txbuilder_fee(tb, FEE_PER_TRANSACTION);
    txbuilder_sign(tb, secretKey);
    txbuilder_pledge(tb, goalId, goalAddr, goalAmount);

    Transaction *tx = txbuilder_build(tb);

    txbuilder_free(tb);
    free(utxos);

    return tx;
}
