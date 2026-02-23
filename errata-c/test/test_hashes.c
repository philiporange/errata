/*
 * Test that the C implementation can load and verify the existing blockchain.
 * Loads data/node1/blocks.json and verifies every block hash matches.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blockchain/block.h"
#include "blockchain/transaction.h"
#include "blockchain/blockchain.h"
#include "config.h"
#include "util/db.h"
#include "util/log.h"
#include "cJSON.h"

static int tests_passed = 0;
static int tests_failed = 0;

static void test_load_and_verify_blockchain(void) {
    const char *blocks_path = "data/node1/blocks.json";

    printf("Loading blockchain from %s ...\n", blocks_path);
    cJSON *json = db_read(blocks_path);
    if (!json) {
        printf("SKIP: Could not read %s (run from project root)\n", blocks_path);
        return;
    }

    if (!cJSON_IsArray(json)) {
        printf("FAIL: blocks.json is not an array\n");
        tests_failed++;
        cJSON_Delete(json);
        return;
    }

    int count = cJSON_GetArraySize(json);
    printf("Found %d blocks\n", count);

    Block **blocks = calloc(count, sizeof(Block *));
    int parse_errors = 0;

    for (int i = 0; i < count; i++) {
        cJSON *block_json = cJSON_GetArrayItem(json, i);
        blocks[i] = block_from_json(block_json);
        if (!blocks[i]) {
            printf("FAIL: Could not parse block %d\n", i);
            parse_errors++;
            continue;
        }

        /* Get the hash from the original JSON for comparison */
        cJSON *hash_item = cJSON_GetObjectItem(block_json, "hash");
        if (hash_item && cJSON_IsString(hash_item)) {
            if (strcmp(blocks[i]->hash, hash_item->valuestring) != 0) {
                printf("FAIL: Block %d hash mismatch\n", i);
                printf("  Expected: %s\n", hash_item->valuestring);
                printf("  Got:      %s\n", blocks[i]->hash);
                tests_failed++;
            } else {
                tests_passed++;
                if (i < 5 || i == count - 1) {
                    printf("  Block %d: hash OK (%s)\n", i, blocks[i]->hash);
                } else if (i == 5) {
                    printf("  ... (verifying remaining blocks) ...\n");
                }
            }
        }
    }

    if (parse_errors > 0) {
        printf("FAIL: %d blocks failed to parse\n", parse_errors);
        tests_failed += parse_errors;
    }

    /* Also verify genesis block matches expected hash */
    if (count > 0 && blocks[0]) {
        printf("\nGenesis block hash: %s\n", blocks[0]->hash);
        if (strcmp(blocks[0]->hash, GENESIS_BLOCK_HASH) == 0) {
            printf("  Genesis hash matches expected value: PASS\n");
        } else {
            printf("  Genesis hash MISMATCH!\n");
            printf("  Expected: %s\n", GENESIS_BLOCK_HASH);
        }
    }

    /* Verify chain linkage */
    printf("\nVerifying chain linkage...\n");
    int linkage_ok = 1;
    for (int i = 1; i < count; i++) {
        if (!blocks[i] || !blocks[i-1]) continue;
        if (strcmp(blocks[i]->previousHash, blocks[i-1]->hash) != 0) {
            printf("FAIL: Block %d previousHash doesn't match block %d hash\n", i, i-1);
            printf("  Block %d hash:        %s\n", i-1, blocks[i-1]->hash);
            printf("  Block %d previousHash: %s\n", i, blocks[i]->previousHash);
            linkage_ok = 0;
            tests_failed++;
        }
    }
    if (linkage_ok) {
        printf("  Chain linkage: PASS (all %d links verified)\n", count - 1);
        tests_passed++;
    }

    /* Verify difficulty */
    printf("\nVerifying proof-of-work difficulty...\n");
    int pow_ok = 1;
    for (int i = 1; i < count; i++) {
        if (!blocks[i]) continue;
        int64_t block_diff = block_get_difficulty(blocks[i]);
        int64_t target_diff = config_get_difficulty(blocks, count, blocks[i]->index);
        if (block_diff >= target_diff) {
            printf("FAIL: Block %d difficulty %ld >= target %ld\n",
                   i, (long)block_diff, (long)target_diff);
            pow_ok = 0;
            tests_failed++;
            if (tests_failed > 10) {
                printf("  (stopping after 10 failures)\n");
                break;
            }
        }
    }
    if (pow_ok) {
        printf("  Proof-of-work: PASS (all %d blocks valid)\n", count - 1);
        tests_passed++;
    }

    /* Cleanup */
    for (int i = 0; i < count; i++) {
        if (blocks[i]) block_free(blocks[i]);
    }
    free(blocks);
    cJSON_Delete(json);
}

int main(void) {
    log_init("test", LOG_LEVEL_ERROR);

    printf("=== Errata Hash Verification Tests ===\n\n");

    test_load_and_verify_blockchain();

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
