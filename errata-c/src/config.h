#ifndef ERRATA_CONFIG_H
#define ERRATA_CONFIG_H

#include <stdint.h>
#include <stddef.h>

#define MINING_REWARD         5000000000LL
#define FEE_PER_TRANSACTION   1LL
#define TRANSACTIONS_PER_BLOCK 2
#define PLEDGE_MIN_BLOCKS      3
#define PLEDGE_MIN_SPACING     5

#define ADJUSTMENT_INTERVAL   60
#define TARGET_BLOCK_TIME     60
#define TARGET_WINDOW_TIME    (ADJUSTMENT_INTERVAL * TARGET_BLOCK_TIME)
#define INITIAL_DIFFICULTY    100000000000000LL

/* PBKDF2 salt used for key derivation */
#define PBKDF2_SALT "0ffaa74d206930aaece253f090c88dbe6685b9e66ec49ad988d84fd7dff230d1"
#define PBKDF2_ITERATIONS 10000
#define PBKDF2_KEY_LENGTH 512

/* Genesis block transaction ID */
#define GENESIS_TX_ID "63ec3ac02f822450039df13ddf7c3c0f19bab4acd4dc928c62fcd78d5ebc6dba"
#define GENESIS_TX_HASH "c0f236ff133f5edbdeb0dc25e72338ee45a24fb0443edbe309b2738f0d49fcd5"
#define GENESIS_BLOCK_HASH "2e2bb570cc7d1220ae9caf03d4c351877e49e33629eb51deea26a5f740dfae9e"
#define GENESIS_PREVIOUS_HASH "0"
#define GENESIS_TIMESTAMP 1465154705

/* Forward declarations */
struct Block;
struct Transaction;

/* Get the genesis block (caller must free) */
struct Block *config_genesis_block(void);

/* Calculate difficulty for a given block index */
int64_t config_get_difficulty(struct Block **blocks, int num_blocks, int index);

#endif
