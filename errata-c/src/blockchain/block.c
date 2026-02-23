#include "blockchain/block.h"
#include "blockchain/transaction.h"
#include "json/json_serialize.h"
#include "crypto/crypto_util.h"
#include "util/strbuilder.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>

Block *block_from_json(const cJSON *json) {
    if (!json) return NULL;

    Block *block = calloc(1, sizeof(Block));
    if (!block) return NULL;

    /* index */
    const cJSON *idx = cJSON_GetObjectItemCaseSensitive(json, "index");
    if (cJSON_IsNumber(idx)) {
        block->index = idx->valueint;
    }

    /* previousHash */
    const cJSON *prev = cJSON_GetObjectItemCaseSensitive(json, "previousHash");
    if (cJSON_IsString(prev) && prev->valuestring) {
        strncpy(block->previousHash, prev->valuestring, sizeof(block->previousHash) - 1);
        block->previousHash[sizeof(block->previousHash) - 1] = '\0';
    }

    /* timestamp (could be integer or float) */
    const cJSON *ts = cJSON_GetObjectItemCaseSensitive(json, "timestamp");
    if (cJSON_IsNumber(ts)) {
        block->timestamp = ts->valuedouble;
    }

    /* nonce */
    const cJSON *nc = cJSON_GetObjectItemCaseSensitive(json, "nonce");
    if (cJSON_IsNumber(nc)) {
        block->nonce = (int64_t)nc->valuedouble;
    }

    /* transactions */
    const cJSON *txs = cJSON_GetObjectItemCaseSensitive(json, "transactions");
    if (cJSON_IsArray(txs)) {
        int count = cJSON_GetArraySize(txs);
        block->num_transactions = count;
        if (count > 0) {
            block->transactions = calloc(count, sizeof(Transaction *));
            if (block->transactions) {
                for (int i = 0; i < count; i++) {
                    const cJSON *tx_json = cJSON_GetArrayItem(txs, i);
                    block->transactions[i] = transaction_from_json(tx_json);
                }
            }
        }
    }

    /* Compute hash after parsing all fields */
    block_compute_hash(block);

    return block;
}

void block_compute_hash(Block *block) {
    if (!block) return;

    /*
     * Hash input: toString(index) + previousHash + toString(timestamp)
     *           + JSON.stringify(transactions) + toString(nonce)
     */
    StrBuilder sb;
    sb_init(&sb);

    /* index as decimal integer */
    char int_buf[32];
    snprintf(int_buf, sizeof(int_buf), "%d", block->index);
    sb_append(&sb, int_buf);

    /* previousHash as-is */
    sb_append(&sb, block->previousHash);

    /* timestamp: JS Number.toString() compatible */
    char ts_buf[64];
    format_js_number(block->timestamp, ts_buf, sizeof(ts_buf));
    sb_append(&sb, ts_buf);

    /* JSON.stringify(transactions) */
    char *txs_json = json_serialize_transactions(block->transactions,
                                                  block->num_transactions);
    if (txs_json) {
        sb_append(&sb, txs_json);
        free(txs_json);
    } else {
        sb_append(&sb, "[]");
    }

    /* nonce as decimal integer */
    char nonce_buf[32];
    format_int64(block->nonce, nonce_buf, sizeof(nonce_buf));
    sb_append(&sb, nonce_buf);

    /* SHA-256 hex hash */
    const char *input = sb_str(&sb);
    crypto_sha256_hex(input, sb_length(&sb), block->hash);

    sb_free(&sb);
}

int64_t block_get_difficulty(const Block *block) {
    if (!block) return 0;

    /* Parse first 14 hex characters of hash as a 56-bit integer
     * Equivalent to: parseInt(hash.substring(0, 14), 16) */
    char hex14[15];
    memcpy(hex14, block->hash, 14);
    hex14[14] = '\0';

    int64_t difficulty = 0;
    for (int i = 0; i < 14; i++) {
        char c = hex14[i];
        int digit;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = 10 + (c - 'a');
        } else if (c >= 'A' && c <= 'F') {
            digit = 10 + (c - 'A');
        } else {
            digit = 0;
        }
        difficulty = (difficulty << 4) | digit;
    }

    return difficulty;
}

void block_free(Block *block) {
    if (!block) return;

    if (block->transactions) {
        for (int i = 0; i < block->num_transactions; i++) {
            transaction_free(block->transactions[i]);
        }
        free(block->transactions);
    }

    free(block);
}

Block *block_clone(const Block *block) {
    if (!block) return NULL;

    Block *clone = calloc(1, sizeof(Block));
    if (!clone) return NULL;

    clone->index = block->index;
    memcpy(clone->previousHash, block->previousHash, sizeof(clone->previousHash));
    clone->timestamp = block->timestamp;
    clone->nonce = block->nonce;
    memcpy(clone->hash, block->hash, sizeof(clone->hash));
    clone->num_transactions = block->num_transactions;

    if (block->num_transactions > 0 && block->transactions) {
        clone->transactions = calloc(block->num_transactions, sizeof(Transaction *));
        if (!clone->transactions) {
            free(clone);
            return NULL;
        }
        for (int i = 0; i < block->num_transactions; i++) {
            clone->transactions[i] = transaction_clone(block->transactions[i]);
            if (block->transactions[i] && !clone->transactions[i]) {
                /* Clone failed; clean up partial clone */
                for (int j = 0; j < i; j++) {
                    transaction_free(clone->transactions[j]);
                }
                free(clone->transactions);
                free(clone);
                return NULL;
            }
        }
    }

    return clone;
}
