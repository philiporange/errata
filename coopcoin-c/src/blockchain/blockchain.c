#include "blockchain/blockchain.h"
#include "blockchain/block.h"
#include "blockchain/transaction.h"
#include "config.h"
#include "json/json_serialize.h"
#include "crypto/crypto_util.h"
#include "util/db.h"
#include "util/log.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <pthread.h>

/* -------------------------------------------------------------------------
 * Internal helpers
 * ------------------------------------------------------------------------- */

#define INITIAL_CAP 16

/* Save all blocks to disk */
static void save_blocks(Blockchain *bc) {
    char *json = json_serialize_blocks(bc->blocks, bc->num_blocks);
    if (json) {
        db_write(bc->blocks_path, json);
        free(json);
    }
}

/* Save all pending transactions to disk */
static void save_transactions(Blockchain *bc) {
    char *json = json_serialize_transactions(bc->transactions, bc->num_transactions);
    if (json) {
        db_write(bc->transactions_path, json);
        free(json);
    }
}

/* Check if a transaction ID exists in a chain of blocks */
static int tx_in_chain(Block **chain, int count, const char *tx_id) {
    for (int i = 0; i < count; i++) {
        if (!chain[i]) continue;
        for (int j = 0; j < chain[i]->num_transactions; j++) {
            if (chain[i]->transactions[j] &&
                strcmp(chain[i]->transactions[j]->id, tx_id) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

/* Remove from pending transactions any that appear in the given block */
static void remove_block_txs_from_pending(Blockchain *bc, const Block *block) {
    for (int t = 0; t < block->num_transactions; t++) {
        if (!block->transactions[t]) continue;
        const char *tx_id = block->transactions[t]->id;
        for (int p = 0; p < bc->num_transactions; p++) {
            if (bc->transactions[p] &&
                strcmp(bc->transactions[p]->id, tx_id) == 0) {
                transaction_free(bc->transactions[p]);
                /* Shift remaining entries left */
                for (int k = p; k < bc->num_transactions - 1; k++) {
                    bc->transactions[k] = bc->transactions[k + 1];
                }
                bc->num_transactions--;
                p--; /* re-check current index */
                break;
            }
        }
    }
}

/* Check if a specific UTXO (txId + output index) has been spent as an input
 * in the given chain of blocks. */
static int is_input_spent_in_chain(Block **chain, int count,
                                   const char *tx_id, int output_index) {
    for (int b = 0; b < count; b++) {
        if (!chain[b]) continue;
        for (int t = 0; t < chain[b]->num_transactions; t++) {
            const Transaction *tx = chain[b]->transactions[t];
            if (!tx) continue;
            for (int i = 0; i < tx->data.num_inputs; i++) {
                if (tx->data.inputs[i].transaction &&
                    strcmp(tx->data.inputs[i].transaction, tx_id) == 0 &&
                    tx->data.inputs[i].index == output_index) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* Also check pending transactions for spent inputs */
static int is_input_spent_in_pending(Transaction **txs, int count,
                                     const char *tx_id, int output_index) {
    for (int t = 0; t < count; t++) {
        if (!txs[t]) continue;
        for (int i = 0; i < txs[t]->data.num_inputs; i++) {
            if (txs[t]->data.inputs[i].transaction &&
                strcmp(txs[t]->data.inputs[i].transaction, tx_id) == 0 &&
                txs[t]->data.inputs[i].index == output_index) {
                return 1;
            }
        }
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * blockchain_create
 * Allocate, initialize, and load blockchain from disk (or create genesis).
 * ------------------------------------------------------------------------- */
Blockchain *blockchain_create(const char *db_name) {
    Blockchain *bc = calloc(1, sizeof(Blockchain));
    if (!bc) return NULL;

    bc->db_name = strdup(db_name);

    /* Set file paths */
    snprintf(bc->blocks_path, sizeof(bc->blocks_path),
             "data/%s/blocks.json", db_name);
    snprintf(bc->transactions_path, sizeof(bc->transactions_path),
             "data/%s/transactions.json", db_name);

    /* Initialize read-write lock */
    pthread_rwlock_init(&bc->lock, NULL);

    /* Initialize dynamic arrays */
    bc->blocks_cap = INITIAL_CAP;
    bc->blocks = calloc(bc->blocks_cap, sizeof(Block *));
    bc->num_blocks = 0;

    bc->transactions_cap = INITIAL_CAP;
    bc->transactions = calloc(bc->transactions_cap, sizeof(Transaction *));
    bc->num_transactions = 0;

    /* Load blocks from disk */
    cJSON *blocks_json = db_read(bc->blocks_path);
    if (blocks_json && cJSON_IsArray(blocks_json)) {
        int count = cJSON_GetArraySize(blocks_json);
        while (bc->blocks_cap < count) {
            bc->blocks_cap *= 2;
        }
        free(bc->blocks);
        bc->blocks = calloc(bc->blocks_cap, sizeof(Block *));
        for (int i = 0; i < count; i++) {
            cJSON *item = cJSON_GetArrayItem(blocks_json, i);
            bc->blocks[i] = block_from_json(item);
        }
        bc->num_blocks = count;
    }
    if (blocks_json) cJSON_Delete(blocks_json);

    /* Load pending transactions from disk */
    cJSON *txs_json = db_read(bc->transactions_path);
    if (txs_json && cJSON_IsArray(txs_json)) {
        int count = cJSON_GetArraySize(txs_json);
        while (bc->transactions_cap < count) {
            bc->transactions_cap *= 2;
        }
        free(bc->transactions);
        bc->transactions = calloc(bc->transactions_cap, sizeof(Transaction *));
        for (int i = 0; i < count; i++) {
            cJSON *item = cJSON_GetArrayItem(txs_json, i);
            bc->transactions[i] = transaction_from_json(item);
        }
        bc->num_transactions = count;
    }
    if (txs_json) cJSON_Delete(txs_json);

    /* If no blocks, create genesis block */
    if (bc->num_blocks == 0) {
        Block *genesis = config_genesis_block();
        if (genesis) {
            if (bc->num_blocks >= bc->blocks_cap) {
                bc->blocks_cap *= 2;
                bc->blocks = realloc(bc->blocks, bc->blocks_cap * sizeof(Block *));
            }
            bc->blocks[bc->num_blocks++] = genesis;
            save_blocks(bc);
        }
    }

    /* Remove pending transactions that already appear in blocks */
    for (int p = bc->num_transactions - 1; p >= 0; p--) {
        if (bc->transactions[p] &&
            tx_in_chain(bc->blocks, bc->num_blocks, bc->transactions[p]->id)) {
            transaction_free(bc->transactions[p]);
            for (int k = p; k < bc->num_transactions - 1; k++) {
                bc->transactions[k] = bc->transactions[k + 1];
            }
            bc->num_transactions--;
        }
    }

    LOG_INFO("Blockchain '%s' loaded: %d blocks, %d pending transactions",
             db_name, bc->num_blocks, bc->num_transactions);

    return bc;
}

/* -------------------------------------------------------------------------
 * blockchain_free
 * ------------------------------------------------------------------------- */
void blockchain_free(Blockchain *bc) {
    if (!bc) return;

    pthread_rwlock_destroy(&bc->lock);

    for (int i = 0; i < bc->num_blocks; i++) {
        block_free(bc->blocks[i]);
    }
    free(bc->blocks);

    for (int i = 0; i < bc->num_transactions; i++) {
        transaction_free(bc->transactions[i]);
    }
    free(bc->transactions);

    free(bc->db_name);
    free(bc);
}

/* -------------------------------------------------------------------------
 * Accessors (read-locked)
 * ------------------------------------------------------------------------- */

Block **blockchain_get_all_blocks(Blockchain *bc, int *count) {
    if (!bc) { if (count) *count = 0; return NULL; }
    pthread_rwlock_rdlock(&bc->lock);
    if (count) *count = bc->num_blocks;
    Block **result = bc->blocks;
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

Block *blockchain_get_block_by_index(Blockchain *bc, int index) {
    if (!bc) return NULL;
    pthread_rwlock_rdlock(&bc->lock);
    Block *result = NULL;
    for (int i = 0; i < bc->num_blocks; i++) {
        if (bc->blocks[i] && bc->blocks[i]->index == index) {
            result = bc->blocks[i];
            break;
        }
    }
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

Block *blockchain_get_block_by_hash(Blockchain *bc, const char *hash) {
    if (!bc || !hash) return NULL;
    pthread_rwlock_rdlock(&bc->lock);
    Block *result = NULL;
    for (int i = 0; i < bc->num_blocks; i++) {
        if (bc->blocks[i] && strcmp(bc->blocks[i]->hash, hash) == 0) {
            result = bc->blocks[i];
            break;
        }
    }
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

Block *blockchain_get_last_block(Blockchain *bc) {
    if (!bc) return NULL;
    pthread_rwlock_rdlock(&bc->lock);
    Block *result = NULL;
    if (bc->num_blocks > 0) {
        result = bc->blocks[bc->num_blocks - 1];
    }
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

int64_t blockchain_get_difficulty(Blockchain *bc, int index) {
    if (!bc) return INITIAL_DIFFICULTY;
    pthread_rwlock_rdlock(&bc->lock);
    int64_t diff = config_get_difficulty(bc->blocks, bc->num_blocks, index);
    pthread_rwlock_unlock(&bc->lock);
    return diff;
}

Transaction **blockchain_get_all_transactions(Blockchain *bc, int *count) {
    if (!bc) { if (count) *count = 0; return NULL; }
    pthread_rwlock_rdlock(&bc->lock);
    if (count) *count = bc->num_transactions;
    Transaction **result = bc->transactions;
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

Transaction *blockchain_get_transaction_by_id(Blockchain *bc, const char *id) {
    if (!bc || !id) return NULL;
    pthread_rwlock_rdlock(&bc->lock);
    Transaction *result = NULL;
    /* Search pending transactions */
    for (int i = 0; i < bc->num_transactions; i++) {
        if (bc->transactions[i] && strcmp(bc->transactions[i]->id, id) == 0) {
            result = bc->transactions[i];
            break;
        }
    }
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

Block *blockchain_get_transaction_from_blocks(Blockchain *bc, const char *tx_id) {
    if (!bc || !tx_id) return NULL;
    pthread_rwlock_rdlock(&bc->lock);
    Block *result = NULL;
    for (int i = 0; i < bc->num_blocks; i++) {
        if (!bc->blocks[i]) continue;
        for (int j = 0; j < bc->blocks[i]->num_transactions; j++) {
            if (bc->blocks[i]->transactions[j] &&
                strcmp(bc->blocks[i]->transactions[j]->id, tx_id) == 0) {
                result = bc->blocks[i];
                goto found;
            }
        }
    }
found:
    pthread_rwlock_unlock(&bc->lock);
    return result;
}

/* -------------------------------------------------------------------------
 * blockchain_check_transaction
 * Validate a transaction against the chain state.
 * Returns 1 on success, 0 on failure (error message in err).
 * ------------------------------------------------------------------------- */
int blockchain_check_transaction(Blockchain *bc, const Transaction *tx,
                                 Block **ref_chain, int ref_count,
                                 char *err, size_t err_size) {
    if (!tx) {
        if (err) snprintf(err, err_size, "Transaction is NULL");
        return 0;
    }

    /* Use the reference chain if provided, otherwise use bc's blocks */
    Block **chain = ref_chain ? ref_chain : bc->blocks;
    int chain_count = ref_chain ? ref_count : bc->num_blocks;

    /* Structural / signature check */
    if (!transaction_check(tx, err, err_size)) {
        return 0;
    }

    /* Check transaction is not already in chain */
    if (tx_in_chain(chain, chain_count, tx->id)) {
        if (err) snprintf(err, err_size,
                          "Transaction '%s' is already in the blockchain", tx->id);
        return 0;
    }

    /* For regular and pledge types, verify all inputs reference unspent outputs */
    if (strcmp(tx->type, "regular") == 0 || strcmp(tx->type, "pledge") == 0) {
        for (int i = 0; i < tx->data.num_inputs; i++) {
            const TxInput *inp = &tx->data.inputs[i];
            if (!inp->transaction) continue;

            /* Verify the input references a valid output in the chain */
            int found = 0;
            for (int b = 0; b < chain_count; b++) {
                if (!chain[b]) continue;
                for (int t = 0; t < chain[b]->num_transactions; t++) {
                    const Transaction *chain_tx = chain[b]->transactions[t];
                    if (!chain_tx) continue;
                    if (strcmp(chain_tx->id, inp->transaction) == 0) {
                        if (inp->index >= 0 && inp->index < chain_tx->data.num_outputs) {
                            found = 1;
                        }
                        goto input_search_done;
                    }
                }
            }
input_search_done:
            if (!found) {
                if (err) snprintf(err, err_size,
                                  "Input %d references unknown or invalid output "
                                  "(tx: %.16s..., index: %d)",
                                  i, inp->transaction, inp->index);
                return 0;
            }

            /* Verify the input is not already spent in the chain */
            if (is_input_spent_in_chain(chain, chain_count,
                                        inp->transaction, inp->index)) {
                if (err) snprintf(err, err_size,
                                  "Input %d is already spent (tx: %.16s..., index: %d)",
                                  i, inp->transaction, inp->index);
                return 0;
            }
        }
    }

    /* Pledge-specific checks */
    if (strcmp(tx->type, "pledge") == 0 && tx->data.has_pledge) {
        const PledgeData *pledge = &tx->data.pledge;

        /* Verify goalAddress and goalAmount are consistent with existing pledges
         * for the same goalId in the chain */
        for (int b = 0; b < chain_count; b++) {
            if (!chain[b]) continue;
            for (int t = 0; t < chain[b]->num_transactions; t++) {
                const Transaction *chain_tx = chain[b]->transactions[t];
                if (!chain_tx) continue;
                if (strcmp(chain_tx->type, "pledge") != 0 ||
                    !chain_tx->data.has_pledge) continue;
                if (strcmp(chain_tx->data.pledge.goalId, pledge->goalId) != 0)
                    continue;

                /* Same goalId: goalAddress and goalAmount must match */
                if (strcmp(chain_tx->data.pledge.goalAddress,
                           pledge->goalAddress) != 0) {
                    if (err) snprintf(err, err_size,
                                      "Pledge goalAddress mismatch for goalId '%s'",
                                      pledge->goalId);
                    return 0;
                }
                if (chain_tx->data.pledge.goalAmount != pledge->goalAmount) {
                    if (err) snprintf(err, err_size,
                                      "Pledge goalAmount mismatch for goalId '%s'",
                                      pledge->goalId);
                    return 0;
                }

                /* Found a match, no need to keep searching */
                goto pledge_consistency_done;
            }
        }
pledge_consistency_done:

        /* Check pledge spacing: the same sender must wait PLEDGE_MIN_SPACING blocks
         * between pledges to the same goalId */
        if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
            const char *sender = tx->data.inputs[0].address;
            int last_pledge_block = -1;

            for (int b = 0; b < chain_count; b++) {
                if (!chain[b]) continue;
                for (int t = 0; t < chain[b]->num_transactions; t++) {
                    const Transaction *chain_tx = chain[b]->transactions[t];
                    if (!chain_tx) continue;
                    if (strcmp(chain_tx->type, "pledge") != 0 ||
                        !chain_tx->data.has_pledge) continue;
                    if (strcmp(chain_tx->data.pledge.goalId, pledge->goalId) != 0)
                        continue;
                    /* Check if same sender */
                    if (chain_tx->data.num_inputs > 0 &&
                        chain_tx->data.inputs[0].address &&
                        strcmp(chain_tx->data.inputs[0].address, sender) == 0) {
                        if (chain[b]->index > last_pledge_block) {
                            last_pledge_block = chain[b]->index;
                        }
                    }
                }
            }

            if (last_pledge_block >= 0) {
                int current_height = (chain_count > 0) ?
                    chain[chain_count - 1]->index : 0;
                if (current_height - last_pledge_block < PLEDGE_MIN_SPACING) {
                    if (err) snprintf(err, err_size,
                                      "Pledge spacing violation: must wait %d blocks "
                                      "(last at %d, current at %d)",
                                      PLEDGE_MIN_SPACING,
                                      last_pledge_block, current_height);
                    return 0;
                }
            }
        }

        /* Check minimum blocks requirement: chain must have at least
         * PLEDGE_MIN_BLOCKS blocks before pledges are allowed */
        if (chain_count < PLEDGE_MIN_BLOCKS) {
            if (err) snprintf(err, err_size,
                              "Chain must have at least %d blocks for pledges "
                              "(has %d)", PLEDGE_MIN_BLOCKS, chain_count);
            return 0;
        }
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * blockchain_check_block
 * Validate a new block against the previous block and the chain.
 * Returns 1 on success, 0 on failure.
 * ------------------------------------------------------------------------- */
int blockchain_check_block(Blockchain *bc, const Block *new_block,
                           const Block *prev_block,
                           Block **ref_chain, int ref_count,
                           char *err, size_t err_size) {
    if (!new_block || !prev_block) {
        if (err) snprintf(err, err_size, "Block or previous block is NULL");
        return 0;
    }

    Block **chain = ref_chain ? ref_chain : bc->blocks;
    int chain_count = ref_chain ? ref_count : bc->num_blocks;

    /* 1. Check index = prevBlock.index + 1 */
    if (new_block->index != prev_block->index + 1) {
        if (err) snprintf(err, err_size,
                          "Invalid index: expected %d, got %d",
                          prev_block->index + 1, new_block->index);
        return 0;
    }

    /* 2. Check previousHash matches prev block's hash */
    if (strcmp(new_block->previousHash, prev_block->hash) != 0) {
        if (err) snprintf(err, err_size,
                          "Invalid previousHash: expected '%.16s...', got '%.16s...'",
                          prev_block->hash, new_block->previousHash);
        return 0;
    }

    /* 3. Recompute hash, verify it matches */
    Block tmp;
    memcpy(&tmp, new_block, sizeof(Block));
    /* We need to point to the same transactions for hash computation */
    tmp.transactions = new_block->transactions;
    tmp.num_transactions = new_block->num_transactions;
    block_compute_hash(&tmp);

    if (strcmp(tmp.hash, new_block->hash) != 0) {
        if (err) snprintf(err, err_size,
                          "Invalid hash: computed '%.16s...', got '%.16s...'",
                          tmp.hash, new_block->hash);
        return 0;
    }

    /* 4. Check getDifficulty(hash) < networkDifficulty */
    int64_t block_difficulty = block_get_difficulty(new_block);
    int64_t network_difficulty = config_get_difficulty(chain, chain_count,
                                                       new_block->index);
    if (block_difficulty >= network_difficulty) {
        if (err) snprintf(err, err_size,
                          "Block difficulty %" PRId64 " >= network difficulty %" PRId64,
                          block_difficulty, network_difficulty);
        return 0;
    }

    /* 5. Check each transaction with check_transaction */
    for (int t = 0; t < new_block->num_transactions; t++) {
        const Transaction *tx = new_block->transactions[t];
        if (!tx) continue;

        /* fee and reward transactions are exempt from the full check */
        if (strcmp(tx->type, "fee") == 0 || strcmp(tx->type, "reward") == 0) {
            continue;
        }

        if (!blockchain_check_transaction(bc, tx, chain, chain_count,
                                          err, err_size)) {
            return 0;
        }
    }

    /* 6. Check sum(all inputs) + MINING_REWARD >= sum(all outputs) */
    int64_t total_inputs = 0;
    int64_t total_outputs = 0;
    for (int t = 0; t < new_block->num_transactions; t++) {
        const Transaction *tx = new_block->transactions[t];
        if (!tx) continue;
        for (int i = 0; i < tx->data.num_inputs; i++) {
            total_inputs += tx->data.inputs[i].amount;
        }
        for (int o = 0; o < tx->data.num_outputs; o++) {
            total_outputs += tx->data.outputs[o].amount;
        }
    }

    if (total_inputs + MINING_REWARD < total_outputs) {
        if (err) snprintf(err, err_size,
                          "Invalid block amounts: inputs(%" PRId64 ") + reward(%" PRId64
                          ") < outputs(%" PRId64 ")",
                          total_inputs, (int64_t)MINING_REWARD, total_outputs);
        return 0;
    }

    /* 7. Check no double spending within block:
     *    Group inputs by (transaction|index) and check for duplicates */
    for (int t1 = 0; t1 < new_block->num_transactions; t1++) {
        const Transaction *tx1 = new_block->transactions[t1];
        if (!tx1) continue;
        for (int i1 = 0; i1 < tx1->data.num_inputs; i1++) {
            const TxInput *inp1 = &tx1->data.inputs[i1];
            if (!inp1->transaction) continue;

            /* Check against all subsequent inputs in the block */
            for (int t2 = t1; t2 < new_block->num_transactions; t2++) {
                const Transaction *tx2 = new_block->transactions[t2];
                if (!tx2) continue;
                int start_i2 = (t2 == t1) ? i1 + 1 : 0;
                for (int i2 = start_i2; i2 < tx2->data.num_inputs; i2++) {
                    const TxInput *inp2 = &tx2->data.inputs[i2];
                    if (!inp2->transaction) continue;
                    if (strcmp(inp1->transaction, inp2->transaction) == 0 &&
                        inp1->index == inp2->index) {
                        if (err) snprintf(err, err_size,
                                          "Double spending detected: input "
                                          "%.16s...:%d used multiple times",
                                          inp1->transaction, inp1->index);
                        return 0;
                    }
                }
            }
        }
    }

    /* 8. Check at most 1 fee and 1 reward transaction */
    int fee_count = 0;
    int reward_count = 0;
    for (int t = 0; t < new_block->num_transactions; t++) {
        const Transaction *tx = new_block->transactions[t];
        if (!tx) continue;
        if (strcmp(tx->type, "fee") == 0) fee_count++;
        if (strcmp(tx->type, "reward") == 0) reward_count++;
    }
    if (fee_count > 1) {
        if (err) snprintf(err, err_size,
                          "Block has %d fee transactions (max 1)", fee_count);
        return 0;
    }
    if (reward_count > 1) {
        if (err) snprintf(err, err_size,
                          "Block has %d reward transactions (max 1)", reward_count);
        return 0;
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * blockchain_add_block
 * Validate and add a block to the chain.
 * Returns 1 on success, 0 on failure.
 * ------------------------------------------------------------------------- */
int blockchain_add_block(Blockchain *bc, Block *block, int emit) {
    if (!bc || !block) return 0;

    pthread_rwlock_wrlock(&bc->lock);

    /* Validate against last block */
    Block *last = (bc->num_blocks > 0) ? bc->blocks[bc->num_blocks - 1] : NULL;
    if (!last) {
        pthread_rwlock_unlock(&bc->lock);
        LOG_ERROR("Cannot add block: no previous block");
        return 0;
    }

    char err[512] = {0};
    if (!blockchain_check_block(bc, block, last, NULL, 0, err, sizeof(err))) {
        pthread_rwlock_unlock(&bc->lock);
        LOG_ERROR("Block rejected: %s", err);
        return 0;
    }

    /* Add block to chain */
    if (bc->num_blocks >= bc->blocks_cap) {
        bc->blocks_cap *= 2;
        bc->blocks = realloc(bc->blocks, bc->blocks_cap * sizeof(Block *));
    }
    bc->blocks[bc->num_blocks++] = block_clone(block);

    /* Save blocks to disk */
    save_blocks(bc);

    /* Remove block's transactions from pending */
    remove_block_txs_from_pending(bc, block);
    save_transactions(bc);

    LOG_INFO("Block #%d added (hash: %.16s...)", block->index, block->hash);

    pthread_rwlock_unlock(&bc->lock);

    /* Emit callback outside the lock */
    if (emit && bc->on_block_added) {
        bc->on_block_added(bc->on_block_added_ctx, block);
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * blockchain_add_transaction
 * Validate and add a transaction to the pending pool.
 * Returns 1 on success, 0 on failure.
 * ------------------------------------------------------------------------- */
int blockchain_add_transaction(Blockchain *bc, Transaction *tx, int emit) {
    if (!bc || !tx) return 0;

    pthread_rwlock_wrlock(&bc->lock);

    char err[512] = {0};
    if (!blockchain_check_transaction(bc, tx, NULL, 0, err, sizeof(err))) {
        pthread_rwlock_unlock(&bc->lock);
        LOG_ERROR("Transaction rejected: %s", err);
        return 0;
    }

    /* Check it's not already pending */
    for (int i = 0; i < bc->num_transactions; i++) {
        if (bc->transactions[i] && strcmp(bc->transactions[i]->id, tx->id) == 0) {
            pthread_rwlock_unlock(&bc->lock);
            LOG_WARN("Transaction '%s' already pending", tx->id);
            return 0;
        }
    }

    /* Add to pending transactions */
    if (bc->num_transactions >= bc->transactions_cap) {
        bc->transactions_cap *= 2;
        bc->transactions = realloc(bc->transactions,
                                   bc->transactions_cap * sizeof(Transaction *));
    }
    bc->transactions[bc->num_transactions++] = transaction_clone(tx);

    /* Save to disk */
    save_transactions(bc);

    LOG_INFO("Transaction '%s' added to pending pool", tx->id);

    pthread_rwlock_unlock(&bc->lock);

    /* Emit callback outside the lock */
    if (emit && bc->on_tx_added) {
        bc->on_tx_added(bc->on_tx_added_ctx, tx);
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * blockchain_check_chain
 * Verify an entire chain starting from genesis.
 * Returns 1 if valid, 0 if invalid.
 * ------------------------------------------------------------------------- */
int blockchain_check_chain(Blockchain *bc, Block **chain, int count,
                           char *err, size_t err_size) {
    if (count == 0) {
        if (err) snprintf(err, err_size, "Chain is empty");
        return 0;
    }

    /* Verify genesis block */
    Block *genesis = config_genesis_block();
    if (!genesis) {
        if (err) snprintf(err, err_size, "Failed to create genesis block");
        return 0;
    }

    if (strcmp(chain[0]->hash, genesis->hash) != 0) {
        if (err) snprintf(err, err_size,
                          "Invalid genesis block: expected hash '%.16s...', got '%.16s...'",
                          genesis->hash, chain[0]->hash);
        block_free(genesis);
        return 0;
    }
    block_free(genesis);

    /* Validate each subsequent block against its predecessor */
    for (int i = 1; i < count; i++) {
        /* Pass the portion of the chain up to (but not including) block i
         * as the reference chain for checking block validity */
        if (!blockchain_check_block(bc, chain[i], chain[i - 1],
                                    chain, i, err, err_size)) {
            return 0;
        }
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * blockchain_replace_chain
 * Replace the current chain with a longer valid chain.
 * Returns 1 on success, 0 on failure.
 * ------------------------------------------------------------------------- */
int blockchain_replace_chain(Blockchain *bc, Block **new_blocks, int new_count) {
    if (!bc || !new_blocks || new_count == 0) return 0;

    pthread_rwlock_wrlock(&bc->lock);

    /* New chain must be longer */
    if (new_count <= bc->num_blocks) {
        pthread_rwlock_unlock(&bc->lock);
        LOG_WARN("Cannot replace chain: new chain (%d) is not longer than current (%d)",
                 new_count, bc->num_blocks);
        return 0;
    }

    /* Validate the new chain */
    char err[512] = {0};
    if (!blockchain_check_chain(bc, new_blocks, new_count, err, sizeof(err))) {
        pthread_rwlock_unlock(&bc->lock);
        LOG_ERROR("Cannot replace chain: validation failed: %s", err);
        return 0;
    }

    /* Find the divergence point */
    int diverge_index = 0;
    for (int i = 0; i < bc->num_blocks && i < new_count; i++) {
        if (strcmp(bc->blocks[i]->hash, new_blocks[i]->hash) != 0) {
            break;
        }
        diverge_index = i + 1;
    }

    /* Free old blocks from the divergence point */
    for (int i = diverge_index; i < bc->num_blocks; i++) {
        block_free(bc->blocks[i]);
        bc->blocks[i] = NULL;
    }
    bc->num_blocks = diverge_index;

    /* Add divergent blocks from the new chain */
    for (int i = diverge_index; i < new_count; i++) {
        if (bc->num_blocks >= bc->blocks_cap) {
            bc->blocks_cap *= 2;
            bc->blocks = realloc(bc->blocks, bc->blocks_cap * sizeof(Block *));
        }
        bc->blocks[bc->num_blocks++] = block_clone(new_blocks[i]);
    }

    /* Save to disk */
    save_blocks(bc);

    /* Remove any pending transactions now in blocks */
    for (int i = diverge_index; i < bc->num_blocks; i++) {
        remove_block_txs_from_pending(bc, bc->blocks[i]);
    }
    save_transactions(bc);

    LOG_INFO("Chain replaced: now %d blocks (diverged at %d)",
             bc->num_blocks, diverge_index);

    pthread_rwlock_unlock(&bc->lock);

    /* Emit callback */
    if (bc->on_chain_replaced && bc->num_blocks > 0) {
        bc->on_chain_replaced(bc->on_chain_replaced_ctx,
                              bc->blocks[bc->num_blocks - 1]);
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * blockchain_get_unspent_for_address
 * Compute the UTXO set for a given address, taking pledge locking into account.
 *
 * 1. Scan all blocks + pending transactions to collect outputs for address.
 * 2. Collect all inputs (spent outputs).
 * 3. Filter: unspent = outputs not in inputs.
 * 4. Apply pledge locking rules:
 *    - Track pledge outputs (goalId, goalAddress, senderAddress, latest txId per goalId|sender)
 *    - Superseded pledges: sender can reclaim, goalAddress cannot
 *    - Current pledges: if goal met, goalAddress can spend; if not met, sender can reclaim
 * ------------------------------------------------------------------------- */

/* Internal structures for pledge tracking */
typedef struct {
    char tx_id[65];
    int output_index;
    int64_t amount;
    char address[65];     /* output address (= goalAddress for pledge outputs) */
    char sender[65];      /* sender address (first input address of the pledge tx) */
    char goalId[256];
    char goalAddress[65];
    int64_t goalAmount;
    int is_pledge_output; /* 1 if this output came from a pledge transaction (first output) */
} OutputEntry;

typedef struct {
    char key[330];        /* goalId|sender composite key */
    char goalId[256];
    char sender[65];
    char latest_tx_id[65];
    int block_index;      /* block where the latest pledge lives */
} PledgeTracker;

UTXO *blockchain_get_unspent_for_address(Blockchain *bc, const char *address,
                                         int *count) {
    if (!bc || !address) {
        if (count) *count = 0;
        return NULL;
    }

    pthread_rwlock_rdlock(&bc->lock);

    /* Phase 1: Collect all outputs for this address */
    int outputs_cap = 64;
    int num_outputs = 0;
    OutputEntry *outputs = calloc(outputs_cap, sizeof(OutputEntry));

    /* Scan blocks */
    for (int b = 0; b < bc->num_blocks; b++) {
        const Block *block = bc->blocks[b];
        if (!block) continue;
        for (int t = 0; t < block->num_transactions; t++) {
            const Transaction *tx = block->transactions[t];
            if (!tx) continue;

            /* Determine sender address (first input) */
            const char *sender_addr = NULL;
            if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
                sender_addr = tx->data.inputs[0].address;
            }

            for (int o = 0; o < tx->data.num_outputs; o++) {
                if (!tx->data.outputs[o].address) continue;
                if (strcmp(tx->data.outputs[o].address, address) != 0) continue;

                if (num_outputs >= outputs_cap) {
                    outputs_cap *= 2;
                    outputs = realloc(outputs, outputs_cap * sizeof(OutputEntry));
                }
                OutputEntry *entry = &outputs[num_outputs];
                memset(entry, 0, sizeof(OutputEntry));
                strncpy(entry->tx_id, tx->id, 64);
                entry->output_index = o;
                entry->amount = tx->data.outputs[o].amount;
                strncpy(entry->address, tx->data.outputs[o].address, 64);

                /* Track pledge metadata for the first output of pledge txs */
                if (strcmp(tx->type, "pledge") == 0 && tx->data.has_pledge && o == 0) {
                    entry->is_pledge_output = 1;
                    strncpy(entry->goalId, tx->data.pledge.goalId, 255);
                    strncpy(entry->goalAddress, tx->data.pledge.goalAddress, 64);
                    entry->goalAmount = tx->data.pledge.goalAmount;
                    if (sender_addr) {
                        strncpy(entry->sender, sender_addr, 64);
                    }
                }

                num_outputs++;
            }
        }
    }

    /* Scan pending transactions */
    for (int t = 0; t < bc->num_transactions; t++) {
        const Transaction *tx = bc->transactions[t];
        if (!tx) continue;

        const char *sender_addr = NULL;
        if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
            sender_addr = tx->data.inputs[0].address;
        }

        for (int o = 0; o < tx->data.num_outputs; o++) {
            if (!tx->data.outputs[o].address) continue;
            if (strcmp(tx->data.outputs[o].address, address) != 0) continue;

            if (num_outputs >= outputs_cap) {
                outputs_cap *= 2;
                outputs = realloc(outputs, outputs_cap * sizeof(OutputEntry));
            }
            OutputEntry *entry = &outputs[num_outputs];
            memset(entry, 0, sizeof(OutputEntry));
            strncpy(entry->tx_id, tx->id, 64);
            entry->output_index = o;
            entry->amount = tx->data.outputs[o].amount;
            strncpy(entry->address, tx->data.outputs[o].address, 64);

            if (strcmp(tx->type, "pledge") == 0 && tx->data.has_pledge && o == 0) {
                entry->is_pledge_output = 1;
                strncpy(entry->goalId, tx->data.pledge.goalId, 255);
                strncpy(entry->goalAddress, tx->data.pledge.goalAddress, 64);
                entry->goalAmount = tx->data.pledge.goalAmount;
                if (sender_addr) {
                    strncpy(entry->sender, sender_addr, 64);
                }
            }

            num_outputs++;
        }
    }

    /* Phase 2: Collect all spent inputs (from blocks + pending) */
    /* We'll check inline when filtering */

    /* Phase 3: Build pledge tracker - last pledge per (goalId, sender) */
    int trackers_cap = 32;
    int num_trackers = 0;
    PledgeTracker *trackers = calloc(trackers_cap, sizeof(PledgeTracker));

    for (int b = 0; b < bc->num_blocks; b++) {
        const Block *block = bc->blocks[b];
        if (!block) continue;
        for (int t = 0; t < block->num_transactions; t++) {
            const Transaction *tx = block->transactions[t];
            if (!tx) continue;
            if (strcmp(tx->type, "pledge") != 0 || !tx->data.has_pledge) continue;

            const char *sender_addr = NULL;
            if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
                sender_addr = tx->data.inputs[0].address;
            }
            if (!sender_addr) continue;

            /* Build composite key */
            char key[330];
            snprintf(key, sizeof(key), "%s|%s",
                     tx->data.pledge.goalId, sender_addr);

            /* Find or create tracker */
            int found = -1;
            for (int k = 0; k < num_trackers; k++) {
                if (strcmp(trackers[k].key, key) == 0) {
                    found = k;
                    break;
                }
            }
            if (found >= 0) {
                /* Update to latest */
                strncpy(trackers[found].latest_tx_id, tx->id, 64);
                trackers[found].block_index = block->index;
            } else {
                if (num_trackers >= trackers_cap) {
                    trackers_cap *= 2;
                    trackers = realloc(trackers,
                                       trackers_cap * sizeof(PledgeTracker));
                }
                PledgeTracker *pt = &trackers[num_trackers];
                memset(pt, 0, sizeof(PledgeTracker));
                strncpy(pt->key, key, sizeof(pt->key) - 1);
                strncpy(pt->goalId, tx->data.pledge.goalId, 255);
                strncpy(pt->sender, sender_addr, 64);
                strncpy(pt->latest_tx_id, tx->id, 64);
                pt->block_index = block->index;
                num_trackers++;
            }
        }
    }

    /* Also scan pending for pledge tracking */
    for (int t = 0; t < bc->num_transactions; t++) {
        const Transaction *tx = bc->transactions[t];
        if (!tx) continue;
        if (strcmp(tx->type, "pledge") != 0 || !tx->data.has_pledge) continue;

        const char *sender_addr = NULL;
        if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
            sender_addr = tx->data.inputs[0].address;
        }
        if (!sender_addr) continue;

        char key[330];
        snprintf(key, sizeof(key), "%s|%s",
                 tx->data.pledge.goalId, sender_addr);

        int found = -1;
        for (int k = 0; k < num_trackers; k++) {
            if (strcmp(trackers[k].key, key) == 0) {
                found = k;
                break;
            }
        }
        if (found >= 0) {
            strncpy(trackers[found].latest_tx_id, tx->id, 64);
            /* pending transactions have no block index; use a high value */
            trackers[found].block_index = 999999999;
        } else {
            if (num_trackers >= trackers_cap) {
                trackers_cap *= 2;
                trackers = realloc(trackers,
                                   trackers_cap * sizeof(PledgeTracker));
            }
            PledgeTracker *pt = &trackers[num_trackers];
            memset(pt, 0, sizeof(PledgeTracker));
            strncpy(pt->key, key, sizeof(pt->key) - 1);
            strncpy(pt->goalId, tx->data.pledge.goalId, 255);
            strncpy(pt->sender, sender_addr, 64);
            strncpy(pt->latest_tx_id, tx->id, 64);
            pt->block_index = 999999999;
            num_trackers++;
        }
    }

    /* Phase 4: Filter outputs - keep only unspent, applying pledge lock rules */
    int result_cap = 32;
    int result_count = 0;
    UTXO *result = calloc(result_cap, sizeof(UTXO));

    for (int i = 0; i < num_outputs; i++) {
        OutputEntry *entry = &outputs[i];

        /* Check if spent in blocks */
        if (is_input_spent_in_chain(bc->blocks, bc->num_blocks,
                                    entry->tx_id, entry->output_index)) {
            continue;
        }
        /* Check if spent in pending */
        if (is_input_spent_in_pending(bc->transactions, bc->num_transactions,
                                      entry->tx_id, entry->output_index)) {
            continue;
        }

        /* Apply pledge locking rules */
        if (entry->is_pledge_output) {
            /* Find the tracker for this goalId + sender */
            char key[330];
            snprintf(key, sizeof(key), "%s|%s", entry->goalId, entry->sender);

            int is_latest = 0;
            for (int k = 0; k < num_trackers; k++) {
                if (strcmp(trackers[k].key, key) == 0) {
                    if (strcmp(trackers[k].latest_tx_id, entry->tx_id) == 0) {
                        is_latest = 1;
                    }
                    break;
                }
            }

            if (!is_latest) {
                /* Superseded pledge: only sender can reclaim */
                if (strcmp(address, entry->sender) != 0) {
                    continue; /* goalAddress cannot spend superseded pledge */
                }
                /* Sender can reclaim superseded pledges */
            } else {
                /* Current (latest) pledge: check if goal is met */
                int64_t pledge_total = 0;

                /* Compute total pledged for this goalId across all current trackers */
                for (int k = 0; k < num_trackers; k++) {
                    if (strcmp(trackers[k].goalId, entry->goalId) != 0) continue;

                    /* Find the pledge output amount for this tracker's latest tx */
                    for (int j = 0; j < num_outputs; j++) {
                        if (outputs[j].is_pledge_output &&
                            strcmp(outputs[j].tx_id, trackers[k].latest_tx_id) == 0 &&
                            outputs[j].output_index == 0) {
                            pledge_total += outputs[j].amount;
                            break;
                        }
                    }
                }

                int goal_met = (pledge_total >= entry->goalAmount);

                if (goal_met) {
                    /* Goal met: goalAddress can spend */
                    if (strcmp(address, entry->goalAddress) != 0) {
                        /* Sender cannot reclaim when goal is met */
                        continue;
                    }
                } else {
                    /* Goal not met: sender can reclaim */
                    if (strcmp(address, entry->sender) != 0) {
                        continue; /* goalAddress cannot spend if goal not met */
                    }
                }
            }
        }

        /* Add to result */
        if (result_count >= result_cap) {
            result_cap *= 2;
            result = realloc(result, result_cap * sizeof(UTXO));
        }
        UTXO *utxo = &result[result_count];
        strncpy(utxo->transaction, entry->tx_id, 64);
        utxo->transaction[64] = '\0';
        utxo->index = entry->output_index;
        utxo->amount = entry->amount;
        strncpy(utxo->address, entry->address, 64);
        utxo->address[64] = '\0';
        result_count++;
    }

    free(outputs);
    free(trackers);

    pthread_rwlock_unlock(&bc->lock);

    if (count) *count = result_count;
    if (result_count == 0) {
        free(result);
        return NULL;
    }
    return result;
}

/* -------------------------------------------------------------------------
 * blockchain_get_pledge_info
 * Scan chain for pledges to a goalId. Last-wins-per-sender. Returns info.
 * Caller must free with pledge_info_free().
 * ------------------------------------------------------------------------- */
PledgeInfo *blockchain_get_pledge_info(Blockchain *bc, const char *goalId) {
    if (!bc || !goalId) return NULL;

    pthread_rwlock_rdlock(&bc->lock);

    PledgeInfo *info = calloc(1, sizeof(PledgeInfo));
    if (!info) {
        pthread_rwlock_unlock(&bc->lock);
        return NULL;
    }
    strncpy(info->goalId, goalId, sizeof(info->goalId) - 1);

    /* Track latest pledge per sender */
    typedef struct {
        char sender[65];
        char tx_id[65];
        int64_t amount;
    } SenderPledge;

    int sp_cap = 16;
    int sp_count = 0;
    SenderPledge *sp = calloc(sp_cap, sizeof(SenderPledge));

    int found_goal_info = 0;

    /* Scan all blocks */
    for (int b = 0; b < bc->num_blocks; b++) {
        const Block *block = bc->blocks[b];
        if (!block) continue;
        for (int t = 0; t < block->num_transactions; t++) {
            const Transaction *tx = block->transactions[t];
            if (!tx) continue;
            if (strcmp(tx->type, "pledge") != 0 || !tx->data.has_pledge) continue;
            if (strcmp(tx->data.pledge.goalId, goalId) != 0) continue;

            /* Capture goal info from first matching pledge */
            if (!found_goal_info) {
                strncpy(info->goalAddress, tx->data.pledge.goalAddress,
                        sizeof(info->goalAddress) - 1);
                info->goalAmount = tx->data.pledge.goalAmount;
                found_goal_info = 1;
            }

            const char *sender = NULL;
            if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
                sender = tx->data.inputs[0].address;
            }
            if (!sender) continue;

            /* Pledge amount is the first output amount */
            int64_t pledge_amount = 0;
            if (tx->data.num_outputs > 0) {
                pledge_amount = tx->data.outputs[0].amount;
            }

            /* Find or create sender entry (last wins) */
            int found = -1;
            for (int k = 0; k < sp_count; k++) {
                if (strcmp(sp[k].sender, sender) == 0) {
                    found = k;
                    break;
                }
            }
            if (found >= 0) {
                /* Update with latest pledge */
                strncpy(sp[found].tx_id, tx->id, 64);
                sp[found].amount = pledge_amount;
            } else {
                if (sp_count >= sp_cap) {
                    sp_cap *= 2;
                    sp = realloc(sp, sp_cap * sizeof(SenderPledge));
                }
                strncpy(sp[sp_count].sender, sender, 64);
                sp[sp_count].sender[64] = '\0';
                strncpy(sp[sp_count].tx_id, tx->id, 64);
                sp[sp_count].tx_id[64] = '\0';
                sp[sp_count].amount = pledge_amount;
                sp_count++;
            }
        }
    }

    /* Also scan pending transactions */
    for (int t = 0; t < bc->num_transactions; t++) {
        const Transaction *tx = bc->transactions[t];
        if (!tx) continue;
        if (strcmp(tx->type, "pledge") != 0 || !tx->data.has_pledge) continue;
        if (strcmp(tx->data.pledge.goalId, goalId) != 0) continue;

        if (!found_goal_info) {
            strncpy(info->goalAddress, tx->data.pledge.goalAddress,
                    sizeof(info->goalAddress) - 1);
            info->goalAmount = tx->data.pledge.goalAmount;
            found_goal_info = 1;
        }

        const char *sender = NULL;
        if (tx->data.num_inputs > 0 && tx->data.inputs[0].address) {
            sender = tx->data.inputs[0].address;
        }
        if (!sender) continue;

        int64_t pledge_amount = 0;
        if (tx->data.num_outputs > 0) {
            pledge_amount = tx->data.outputs[0].amount;
        }

        int found = -1;
        for (int k = 0; k < sp_count; k++) {
            if (strcmp(sp[k].sender, sender) == 0) {
                found = k;
                break;
            }
        }
        if (found >= 0) {
            strncpy(sp[found].tx_id, tx->id, 64);
            sp[found].amount = pledge_amount;
        } else {
            if (sp_count >= sp_cap) {
                sp_cap *= 2;
                sp = realloc(sp, sp_cap * sizeof(SenderPledge));
            }
            strncpy(sp[sp_count].sender, sender, 64);
            sp[sp_count].sender[64] = '\0';
            strncpy(sp[sp_count].tx_id, tx->id, 64);
            sp[sp_count].tx_id[64] = '\0';
            sp[sp_count].amount = pledge_amount;
            sp_count++;
        }
    }

    /* Build result */
    info->num_pledges = sp_count;
    info->totalPledged = 0;
    if (sp_count > 0) {
        info->pledges = calloc(sp_count, sizeof(*info->pledges));
        for (int i = 0; i < sp_count; i++) {
            strncpy(info->pledges[i].transactionId, sp[i].tx_id, 64);
            info->pledges[i].transactionId[64] = '\0';
            info->pledges[i].amount = sp[i].amount;
            strncpy(info->pledges[i].address, sp[i].sender, 64);
            info->pledges[i].address[64] = '\0';
            info->totalPledged += sp[i].amount;
        }
    }

    info->met = (info->goalAmount > 0 && info->totalPledged >= info->goalAmount) ? 1 : 0;

    free(sp);
    pthread_rwlock_unlock(&bc->lock);

    return info;
}

/* -------------------------------------------------------------------------
 * blockchain_get_pledge_total
 * Quick scan to return just the total pledged for a goalId.
 * ------------------------------------------------------------------------- */
int64_t blockchain_get_pledge_total(Blockchain *bc, const char *goalId) {
    PledgeInfo *info = blockchain_get_pledge_info(bc, goalId);
    if (!info) return 0;
    int64_t total = info->totalPledged;
    pledge_info_free(info);
    return total;
}

/* -------------------------------------------------------------------------
 * pledge_info_free
 * ------------------------------------------------------------------------- */
void pledge_info_free(PledgeInfo *info) {
    if (!info) return;
    free(info->pledges);
    free(info);
}
