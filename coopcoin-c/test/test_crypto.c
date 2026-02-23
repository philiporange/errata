/*
 * Test crypto fundamentals: SHA-256, PBKDF2, Ed25519, JS number formatting, JSON serialization.
 * Validates against known values from the existing JavaScript implementation.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "crypto/crypto_util.h"
#include "crypto/crypto_eddsa.h"
#include "json/json_serialize.h"
#include "blockchain/transaction.h"
#include "blockchain/block.h"
#include "config.h"
#include "util/strbuilder.h"

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) do { printf("  TEST: %s ... ", name); } while(0)
#define PASS() do { printf("PASS\n"); tests_passed++; } while(0)
#define FAIL(msg) do { printf("FAIL: %s\n", msg); tests_failed++; } while(0)
#define ASSERT_STR_EQ(a, b) do { \
    if (strcmp((a), (b)) != 0) { \
        printf("FAIL\n    expected: %s\n    got:      %s\n", (b), (a)); \
        tests_failed++; \
        return; \
    } \
} while(0)

static void test_sha256(void) {
    TEST("SHA-256 empty string");
    char hash[65];
    crypto_sha256_hex("", 0, hash);
    ASSERT_STR_EQ(hash, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    PASS();

    TEST("SHA-256 'hello'");
    crypto_sha256_hex("hello", 5, hash);
    ASSERT_STR_EQ(hash, "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
    PASS();
}

static void test_js_number_format(void) {
    char buf[64];

    TEST("JS number: integer 1465154705");
    format_js_number(1465154705.0, buf, sizeof(buf));
    ASSERT_STR_EQ(buf, "1465154705");
    PASS();

    TEST("JS number: float 1771752703.426");
    format_js_number(1771752703.426, buf, sizeof(buf));
    ASSERT_STR_EQ(buf, "1771752703.426");
    PASS();

    TEST("JS number: integer 0");
    format_js_number(0.0, buf, sizeof(buf));
    ASSERT_STR_EQ(buf, "0");
    PASS();

    TEST("JS number: float 1771752703.548");
    format_js_number(1771752703.548, buf, sizeof(buf));
    ASSERT_STR_EQ(buf, "1771752703.548");
    PASS();

    TEST("JS number: float 1771752852.109");
    format_js_number(1771752852.109, buf, sizeof(buf));
    ASSERT_STR_EQ(buf, "1771752852.109");
    PASS();
}

static void test_genesis_block_hash(void) {
    TEST("Genesis block hash");
    Block *genesis = config_genesis_block();
    ASSERT_STR_EQ(genesis->hash, GENESIS_BLOCK_HASH);
    block_free(genesis);
    PASS();
}

static void test_genesis_tx_hash(void) {
    TEST("Genesis transaction hash");
    Block *genesis = config_genesis_block();
    /* The genesis transaction hash should be computed from:
     * SHA256(id + type + JSON.stringify(data))
     * = SHA256("63ec3ac02f822450039df13ddf7c3c0f19bab4acd4dc928c62fcd78d5ebc6dba" + "regular" + '{"inputs":[],"outputs":[]}')
     */
    ASSERT_STR_EQ(genesis->transactions[0]->hash, GENESIS_TX_HASH);
    block_free(genesis);
    PASS();
}

static void test_pbkdf2(void) {
    TEST("PBKDF2 secret generation");
    /* Generate secret from a known password hash and verify it produces expected length */
    char secret[1025];
    eddsa_generate_secret("test_password_hash", secret);
    /* Should produce a 1024-char hex string (512 bytes) */
    if (strlen(secret) != 1024) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Expected 1024 chars, got %zu", strlen(secret));
        FAIL(msg);
        return;
    }
    PASS();
}

static void test_ed25519_sign_verify(void) {
    TEST("Ed25519 sign and verify round-trip");
    /* Generate a key pair from a known secret */
    char secret[1025];
    eddsa_generate_secret("test_secret_input", secret);

    char public_key[65];
    eddsa_generate_keypair(secret, public_key);

    /* Sign a message */
    const char *message = "abcdef1234567890";
    char signature[129];
    eddsa_sign_hash(secret, message, signature);

    /* Verify */
    int valid = eddsa_verify_signature(public_key, signature, message);
    if (!valid) {
        FAIL("Signature verification failed");
        return;
    }
    PASS();

    TEST("Ed25519 verify with wrong message fails");
    valid = eddsa_verify_signature(public_key, signature, "wrong_message");
    if (valid) {
        FAIL("Should have failed verification with wrong message");
        return;
    }
    PASS();
}

static void test_json_serialize_empty_tx_data(void) {
    TEST("JSON serialize empty tx data");
    TxData data = {0};
    data.inputs = NULL;
    data.num_inputs = 0;
    data.outputs = NULL;
    data.num_outputs = 0;
    data.has_pledge = 0;

    char *json = json_serialize_tx_data(&data);
    ASSERT_STR_EQ(json, "{\"inputs\":[],\"outputs\":[]}");
    free(json);
    PASS();
}

static void test_tx_input_hash_json(void) {
    TEST("JSON serialize tx input for hash");
    char *json = json_serialize_tx_input_for_hash("abc123", 0, "def456");
    ASSERT_STR_EQ(json, "{\"transaction\":\"abc123\",\"index\":0,\"address\":\"def456\"}");
    free(json);
    PASS();
}

int main(void) {
    printf("=== Errata Crypto Tests ===\n\n");

    test_sha256();
    test_js_number_format();
    test_genesis_block_hash();
    test_genesis_tx_hash();
    test_pbkdf2();
    test_ed25519_sign_verify();
    test_json_serialize_empty_tx_data();
    test_tx_input_hash_json();

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
