#ifndef ERRATA_OPERATOR_H
#define ERRATA_OPERATOR_H

#include "operator/wallet.h"
#include "blockchain/blockchain.h"
#include "blockchain/transaction.h"
#include <stdint.h>

typedef struct {
    Wallet **wallets;
    int num_wallets;
    int wallets_cap;
    char wallets_path[512];
    Blockchain *blockchain;
} Operator;

/* Create an operator. Loads wallets from data/{db_name}/wallets.json */
Operator *operator_create(const char *db_name, Blockchain *bc);

/* Free the operator and all owned wallets */
void operator_free(Operator *op);

/* Create a new wallet from a password. Returns pointer into op->wallets (do not free). */
Wallet *operator_create_wallet(Operator *op, const char *password);

/* Get all wallets. Returns pointer into op->wallets (do not free). */
Wallet **operator_get_wallets(Operator *op, int *count);

/* Find a wallet by id. Returns NULL if not found. */
Wallet *operator_get_wallet_by_id(Operator *op, const char *walletId);

/* Check if passwordHash matches the wallet's stored hash. Returns 1 on match, 0 otherwise. */
int operator_check_wallet_password(Operator *op, const char *walletId, const char *passwordHash);

/* Generate a new address for a wallet. Returns publicKey (do not free), or NULL on error. */
char *operator_generate_address(Operator *op, const char *walletId);

/* Get all addresses for a wallet. Caller must free the returned array (not the strings). */
char **operator_get_addresses(Operator *op, const char *walletId, int *count);

/* Get balance for an address (sum of UTXO amounts). Returns -1 if no UTXOs found. */
int64_t operator_get_balance(Operator *op, const char *address);

/* Create a pledge transaction. Caller owns the returned Transaction. */
Transaction *operator_create_pledge_tx(Operator *op, const char *walletId,
    const char *fromAddr, const char *goalId, const char *goalAddr,
    int64_t goalAmount, int64_t amount, const char *changeAddr);

#endif
