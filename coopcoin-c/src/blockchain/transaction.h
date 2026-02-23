#ifndef ERRATA_TRANSACTION_H
#define ERRATA_TRANSACTION_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    char *transaction;  /* UTXO transaction ID */
    int index;          /* UTXO output index */
    int64_t amount;
    char *address;      /* sender public key */
    char *signature;    /* Ed25519 signature */
} TxInput;

typedef struct {
    int64_t amount;
    char *address;      /* recipient public key */
} TxOutput;

typedef struct {
    char *goalId;
    char *goalAddress;
    int64_t goalAmount;
} PledgeData;

typedef struct {
    TxInput *inputs;
    int num_inputs;
    TxOutput *outputs;
    int num_outputs;
    int has_pledge;
    PledgeData pledge;
} TxData;

typedef struct Transaction {
    char id[65];
    char hash[65];
    char type[16];      /* "regular", "pledge", "fee", "reward" */
    TxData data;
} Transaction;

/* Create a new transaction from JSON (cJSON object). Caller owns returned pointer. */
struct cJSON;
Transaction *transaction_from_json(const struct cJSON *json);

/* Compute hash: SHA256(id + type + JSON.stringify(data)) */
void transaction_compute_hash(Transaction *tx);

/* Validate transaction (structural checks, signature verification) */
int transaction_check(const Transaction *tx, char *err_buf, size_t err_size);

/* Free transaction and all owned memory */
void transaction_free(Transaction *tx);

/* Deep copy a transaction */
Transaction *transaction_clone(const Transaction *tx);

#endif
