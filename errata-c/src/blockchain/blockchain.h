#ifndef ERRATA_BLOCKCHAIN_H
#define ERRATA_BLOCKCHAIN_H

#include "blockchain/block.h"
#include "blockchain/transaction.h"
#include <pthread.h>

/* Callback types for events */
typedef void (*block_callback_t)(void *ctx, Block *block);
typedef void (*tx_callback_t)(void *ctx, Transaction *tx);

typedef struct {
    Block **blocks;
    int num_blocks;
    int blocks_cap;

    Transaction **transactions;  /* pending transactions */
    int num_transactions;
    int transactions_cap;

    char *db_name;
    char blocks_path[512];
    char transactions_path[512];

    pthread_rwlock_t lock;

    /* Event callbacks */
    block_callback_t on_block_added;
    void *on_block_added_ctx;
    tx_callback_t on_tx_added;
    void *on_tx_added_ctx;
    block_callback_t on_chain_replaced;
    void *on_chain_replaced_ctx;
} Blockchain;

/* Create and initialize a blockchain (loads from disk or creates genesis) */
Blockchain *blockchain_create(const char *db_name);

/* Destroy and free */
void blockchain_free(Blockchain *bc);

/* Accessors (caller must hold read lock externally for thread safety, or use internally-locked versions) */
Block **blockchain_get_all_blocks(Blockchain *bc, int *count);
Block *blockchain_get_block_by_index(Blockchain *bc, int index);
Block *blockchain_get_block_by_hash(Blockchain *bc, const char *hash);
Block *blockchain_get_last_block(Blockchain *bc);
int64_t blockchain_get_difficulty(Blockchain *bc, int index);

Transaction **blockchain_get_all_transactions(Blockchain *bc, int *count);
Transaction *blockchain_get_transaction_by_id(Blockchain *bc, const char *id);
Block *blockchain_get_transaction_from_blocks(Blockchain *bc, const char *tx_id);

/* Mutations (acquire write lock internally) */
int blockchain_add_block(Blockchain *bc, Block *block, int emit);
int blockchain_add_transaction(Blockchain *bc, Transaction *tx, int emit);
int blockchain_replace_chain(Blockchain *bc, Block **new_blocks, int new_count);

/* Validation */
int blockchain_check_block(Blockchain *bc, const Block *new_block, const Block *prev_block,
                           Block **ref_chain, int ref_count, char *err, size_t err_size);
int blockchain_check_transaction(Blockchain *bc, const Transaction *tx,
                                 Block **ref_chain, int ref_count,
                                 char *err, size_t err_size);
int blockchain_check_chain(Blockchain *bc, Block **chain, int count, char *err, size_t err_size);

/* UTXO and pledge queries */
typedef struct {
    char transaction[65];
    int index;
    int64_t amount;
    char address[65];
} UTXO;

UTXO *blockchain_get_unspent_for_address(Blockchain *bc, const char *address, int *count);

typedef struct {
    char goalId[256];
    char goalAddress[65];
    int64_t goalAmount;
    int64_t totalPledged;
    int met;
    /* pledges array */
    struct {
        char transactionId[65];
        int64_t amount;
        char address[65];
    } *pledges;
    int num_pledges;
} PledgeInfo;

PledgeInfo *blockchain_get_pledge_info(Blockchain *bc, const char *goalId);
int64_t blockchain_get_pledge_total(Blockchain *bc, const char *goalId);
void pledge_info_free(PledgeInfo *info);

#endif
