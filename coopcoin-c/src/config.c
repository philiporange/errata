#include "config.h"
#include "blockchain/block.h"
#include "blockchain/transaction.h"
#include "cJSON.h"

#include <stdlib.h>
#include <math.h>

Block *config_genesis_block(void) {
    /* Build the genesis block as a cJSON object, then parse via block_from_json */
    cJSON *block_json = cJSON_CreateObject();
    cJSON_AddNumberToObject(block_json, "index", 0);
    cJSON_AddStringToObject(block_json, "previousHash", GENESIS_PREVIOUS_HASH);
    cJSON_AddNumberToObject(block_json, "timestamp", GENESIS_TIMESTAMP);
    cJSON_AddNumberToObject(block_json, "nonce", 0);

    /* Build the single genesis transaction */
    cJSON *tx = cJSON_CreateObject();
    cJSON_AddStringToObject(tx, "id", GENESIS_TX_ID);
    cJSON_AddStringToObject(tx, "type", "regular");

    cJSON *data = cJSON_CreateObject();
    cJSON_AddItemToObject(data, "inputs", cJSON_CreateArray());
    cJSON_AddItemToObject(data, "outputs", cJSON_CreateArray());
    cJSON_AddItemToObject(tx, "data", data);

    cJSON *transactions = cJSON_CreateArray();
    cJSON_AddItemToArray(transactions, tx);
    cJSON_AddItemToObject(block_json, "transactions", transactions);

    Block *genesis = block_from_json(block_json);
    cJSON_Delete(block_json);

    return genesis;
}

int64_t config_get_difficulty(struct Block **blocks, int num_blocks, int index) {
    int block_index = (index > 0) ? index : num_blocks;
    int current_epoch = block_index / ADJUSTMENT_INTERVAL;
    int64_t difficulty = INITIAL_DIFFICULTY;

    for (int epoch = 1; epoch <= current_epoch; epoch++) {
        int start_idx = (epoch - 1) * ADJUSTMENT_INTERVAL;
        int end_idx = epoch * ADJUSTMENT_INTERVAL;

        if (start_idx >= num_blocks || end_idx >= num_blocks) {
            break;
        }

        Block *start_block = blocks[start_idx];
        Block *end_block = blocks[end_idx];

        if (start_block == NULL || end_block == NULL) {
            break;
        }

        double actual_time = end_block->timestamp - start_block->timestamp;
        double ratio = actual_time / (double)TARGET_WINDOW_TIME;

        /* Clamp ratio to [0.25, 4.0] */
        if (ratio > 4.0) {
            ratio = 4.0;
        }
        if (ratio < 0.25) {
            ratio = 0.25;
        }

        difficulty = (int64_t)fmax(floor((double)difficulty * ratio), 0.0);
    }

    return difficulty;
}
