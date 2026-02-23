#ifndef ERRATA_BLOCK_H
#define ERRATA_BLOCK_H

#include "blockchain/transaction.h"
#include <stdint.h>

typedef struct Block {
    int index;
    char previousHash[65];
    double timestamp;
    int64_t nonce;
    Transaction **transactions;
    int num_transactions;
    char hash[65];
} Block;

/* Create a block from JSON (cJSON object). Caller owns returned pointer. */
struct cJSON;
Block *block_from_json(const struct cJSON *json);

/* Compute block hash: SHA256(index + previousHash + timestamp + JSON(transactions) + nonce) */
void block_compute_hash(Block *block);

/* Get difficulty from hash (first 14 hex chars as integer) */
int64_t block_get_difficulty(const Block *block);

/* Free block and all owned memory */
void block_free(Block *block);

/* Deep copy a block */
Block *block_clone(const Block *block);

#endif
