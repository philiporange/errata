#include "server/server.h"
#include "blockchain/block.h"
#include "blockchain/transaction.h"
#include "json/json_serialize.h"
#include "crypto/crypto_util.h"
#include "util/log.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* Maximum upload body size (1 MB) */
#define MAX_UPLOAD_SIZE (1024 * 1024)

/* Connection context for accumulating POST/PUT body data */
typedef struct {
    char *data;
    size_t size;
    size_t cap;
} ConnectionContext;

/* ---------------------------------------------------------------------------
 * Utility: send a JSON response with the given HTTP status code.
 * The 'body' string is taken ownership of (MHD_RESPMEM_MUST_FREE).
 * --------------------------------------------------------------------------- */
static enum MHD_Result send_json_response(struct MHD_Connection *connection,
                                          unsigned int status_code,
                                          char *body) {
    size_t len = strlen(body);
    struct MHD_Response *response =
        MHD_create_response_from_buffer(len, body, MHD_RESPMEM_MUST_FREE);
    MHD_add_response_header(response, "Content-Type", "application/json");
    enum MHD_Result ret = MHD_queue_response(connection, status_code, response);
    MHD_destroy_response(response);
    return ret;
}

/* ---------------------------------------------------------------------------
 * Utility: send a plain-text error response. msg is NOT freed by this function.
 * --------------------------------------------------------------------------- */
static enum MHD_Result send_error(struct MHD_Connection *connection,
                                  unsigned int status_code,
                                  const char *msg) {
    char *copy = strdup(msg);
    size_t len = strlen(copy);
    struct MHD_Response *response =
        MHD_create_response_from_buffer(len, copy, MHD_RESPMEM_MUST_FREE);
    MHD_add_response_header(response, "Content-Type", "text/plain");
    enum MHD_Result ret = MHD_queue_response(connection, status_code, response);
    MHD_destroy_response(response);
    return ret;
}

/* ---------------------------------------------------------------------------
 * Utility: check if a string is a valid 64-character hex hash.
 * --------------------------------------------------------------------------- */
static int is_hex64(const char *s) {
    if (!s) return 0;
    int len = 0;
    while (s[len]) {
        if (!isxdigit((unsigned char)s[len])) return 0;
        len++;
    }
    return len == 64;
}

/* ---------------------------------------------------------------------------
 * Utility: check if a string is purely numeric.
 * --------------------------------------------------------------------------- */
static int is_numeric(const char *s) {
    if (!s || !*s) return 0;
    for (int i = 0; s[i]; i++) {
        if (!isdigit((unsigned char)s[i])) return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * Utility: project a wallet into a safe JSON representation {id, addresses[]}.
 * Returns a cJSON_PrintUnformatted string (caller must free).
 * --------------------------------------------------------------------------- */
static char *project_wallet_json(Wallet *w) {
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "id", w->id);
    cJSON *addrs = cJSON_CreateArray();
    for (int i = 0; i < w->num_keypairs; i++) {
        cJSON_AddItemToArray(addrs, cJSON_CreateString(w->keyPairs[i].publicKey));
    }
    cJSON_AddItemToObject(obj, "addresses", addrs);
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    return out;
}

/* ---------------------------------------------------------------------------
 * URL path segment parser.
 *
 * Splits a URL path by '/' into an array of segments.
 * Example: "/blockchain/blocks/latest" -> ["blockchain", "blocks", "latest"]
 * Returns segment count. Caller provides array and must free each segment.
 * --------------------------------------------------------------------------- */
#define MAX_SEGMENTS 16

static int parse_segments(const char *url, char *segments[], int max_seg) {
    int count = 0;
    const char *p = url;

    /* Skip leading slash */
    if (*p == '/') p++;

    while (*p && count < max_seg) {
        const char *slash = strchr(p, '/');
        size_t len;
        if (slash) {
            len = (size_t)(slash - p);
        } else {
            len = strlen(p);
        }
        if (len > 0) {
            segments[count] = malloc(len + 1);
            memcpy(segments[count], p, len);
            segments[count][len] = '\0';
            count++;
        }
        if (slash) {
            p = slash + 1;
        } else {
            break;
        }
    }
    return count;
}

static void free_segments(char *segments[], int count) {
    for (int i = 0; i < count; i++) {
        free(segments[i]);
    }
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/blocks
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_blocks(Server *srv, struct MHD_Connection *conn) {
    int count = 0;
    Block **blocks = blockchain_get_all_blocks(srv->blockchain, &count);
    char *json = json_serialize_blocks(blocks, count);
    return send_json_response(conn, 200, json);
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/blocks/latest
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_latest_block(Server *srv, struct MHD_Connection *conn) {
    Block *last = blockchain_get_last_block(srv->blockchain);
    if (!last) {
        return send_error(conn, 404, "Last block not found");
    }
    char *json = json_serialize_block(last);
    return send_json_response(conn, 200, json);
}

/* ---------------------------------------------------------------------------
 * Route: PUT /blockchain/blocks/latest
 * Receive a block from a peer and check it.
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_put_latest_block(Server *srv, struct MHD_Connection *conn,
                                               const char *body) {
    if (!body || !*body) {
        return send_error(conn, 400, "Empty request body");
    }

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(conn, 400, "Invalid JSON");
    }

    Block *block = block_from_json(json);
    cJSON_Delete(json);
    if (!block) {
        return send_error(conn, 400, "Invalid block data");
    }

    int result = node_check_received_block(srv->node, block);

    if (result < 0) {
        /* result == -1 means we need to query blockchain from peers */
        block_free(block);
        char *msg = strdup("\"Requesting the blockchain to check.\"");
        return send_json_response(conn, 200, msg);
    } else if (result > 0) {
        /* Block was accepted */
        char *out = json_serialize_block(block);
        block_free(block);
        return send_json_response(conn, 200, out);
    } else {
        /* result == 0: blockchain is up to date */
        block_free(block);
        return send_error(conn, 409, "Blockchain is update.");
    }
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/blocks/{hash}  (64 hex chars)
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_block_by_hash(Server *srv, struct MHD_Connection *conn,
                                                const char *hash) {
    Block *block = blockchain_get_block_by_hash(srv->blockchain, hash);
    if (!block) {
        char err[256];
        snprintf(err, sizeof(err), "Block not found with hash '%s'", hash);
        return send_error(conn, 404, err);
    }
    char *json = json_serialize_block(block);
    return send_json_response(conn, 200, json);
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/blocks/{index}  (numeric)
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_block_by_index(Server *srv, struct MHD_Connection *conn,
                                                 const char *index_str) {
    int index = atoi(index_str);
    Block *block = blockchain_get_block_by_index(srv->blockchain, index);
    if (!block) {
        char err[256];
        snprintf(err, sizeof(err), "Block not found with index '%s'", index_str);
        return send_error(conn, 404, err);
    }
    char *json = json_serialize_block(block);
    return send_json_response(conn, 200, json);
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/blocks/transactions/{transactionId}
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_tx_from_blocks(Server *srv, struct MHD_Connection *conn,
                                                 const char *txId) {
    Block *block = blockchain_get_transaction_from_blocks(srv->blockchain, txId);
    if (!block) {
        char err[256];
        snprintf(err, sizeof(err), "Transaction '%s' not found in any block", txId);
        return send_error(conn, 404, err);
    }
    /* Return the transaction, not the block. Find it inside the block. */
    for (int i = 0; i < block->num_transactions; i++) {
        if (strcmp(block->transactions[i]->id, txId) == 0) {
            char *json = json_serialize_transaction(block->transactions[i]);
            return send_json_response(conn, 200, json);
        }
    }
    /* Should not reach here if blockchain_get_transaction_from_blocks works correctly */
    char err[256];
    snprintf(err, sizeof(err), "Transaction '%s' not found in any block", txId);
    return send_error(conn, 404, err);
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/transactions
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_transactions(Server *srv, struct MHD_Connection *conn) {
    int count = 0;
    Transaction **txs = blockchain_get_all_transactions(srv->blockchain, &count);
    char *json = json_serialize_transactions(txs, count);
    return send_json_response(conn, 200, json);
}

/* ---------------------------------------------------------------------------
 * Route: POST /blockchain/transactions
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_post_transaction(Server *srv, struct MHD_Connection *conn,
                                               const char *body) {
    if (!body || !*body) {
        return send_error(conn, 400, "Empty request body");
    }

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(conn, 400, "Invalid JSON");
    }

    Transaction *tx = transaction_from_json(json);
    cJSON_Delete(json);
    if (!tx) {
        return send_error(conn, 400, "Invalid transaction data");
    }

    /* Check if transaction already exists */
    Transaction *existing = blockchain_get_transaction_by_id(srv->blockchain, tx->id);
    if (existing) {
        char err[256];
        snprintf(err, sizeof(err), "Transaction '%s' already exists", tx->id);
        transaction_free(tx);
        return send_error(conn, 409, err);
    }

    char err_buf[512];
    int rc = blockchain_add_transaction(srv->blockchain, tx, 1);
    if (!rc) {
        snprintf(err_buf, sizeof(err_buf), "Failed to add transaction");
        transaction_free(tx);
        return send_error(conn, 400, err_buf);
    }

    /* Transaction was added to the pool. Serialize it back. */
    char *out = json_serialize_transaction(tx);
    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/transactions/unspent?address=...
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_unspent(Server *srv, struct MHD_Connection *conn) {
    const char *address = MHD_lookup_connection_value(conn, MHD_GET_ARGUMENT_KIND, "address");

    int count = 0;
    UTXO *utxos = blockchain_get_unspent_for_address(srv->blockchain, address, &count);

    /* Build JSON array of UTXOs */
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "transaction", utxos[i].transaction);
        cJSON_AddNumberToObject(item, "index", utxos[i].index);
        cJSON_AddNumberToObject(item, "amount", (double)utxos[i].amount);
        cJSON_AddStringToObject(item, "address", utxos[i].address);
        cJSON_AddItemToArray(arr, item);
    }
    free(utxos);

    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /blockchain/pledges/{goalId}
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_pledges(Server *srv, struct MHD_Connection *conn,
                                          const char *goalId) {
    PledgeInfo *info = blockchain_get_pledge_info(srv->blockchain, goalId);
    if (!info || info->goalAmount == 0) {
        char err[256];
        snprintf(err, sizeof(err), "No pledges found for goalId '%s'", goalId);
        if (info) pledge_info_free(info);
        return send_error(conn, 404, err);
    }

    /* Serialize pledge info to JSON */
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "goalId", info->goalId);
    cJSON_AddStringToObject(obj, "goalAddress", info->goalAddress);
    cJSON_AddNumberToObject(obj, "goalAmount", (double)info->goalAmount);
    cJSON_AddNumberToObject(obj, "totalPledged", (double)info->totalPledged);
    cJSON_AddBoolToObject(obj, "met", info->met);

    cJSON *pledges_arr = cJSON_CreateArray();
    for (int i = 0; i < info->num_pledges; i++) {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddStringToObject(p, "transactionId", info->pledges[i].transactionId);
        cJSON_AddNumberToObject(p, "amount", (double)info->pledges[i].amount);
        cJSON_AddStringToObject(p, "address", info->pledges[i].address);
        cJSON_AddItemToArray(pledges_arr, p);
    }
    cJSON_AddItemToObject(obj, "pledges", pledges_arr);

    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    pledge_info_free(info);

    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /operator/wallets
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_wallets(Server *srv, struct MHD_Connection *conn) {
    int count = 0;
    Wallet **wallets = operator_get_wallets(srv->operator_, &count);

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "id", wallets[i]->id);
        cJSON *addrs = cJSON_CreateArray();
        for (int j = 0; j < wallets[i]->num_keypairs; j++) {
            cJSON_AddItemToArray(addrs,
                cJSON_CreateString(wallets[i]->keyPairs[j].publicKey));
        }
        cJSON_AddItemToObject(obj, "addresses", addrs);
        cJSON_AddItemToArray(arr, obj);
    }

    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: POST /operator/wallets
 * Body: { "password": "..." }
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_post_wallet(Server *srv, struct MHD_Connection *conn,
                                          const char *body) {
    if (!body || !*body) {
        return send_error(conn, 400, "Empty request body");
    }

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(conn, 400, "Invalid JSON");
    }

    cJSON *pw_item = cJSON_GetObjectItemCaseSensitive(json, "password");
    if (!pw_item || !cJSON_IsString(pw_item)) {
        cJSON_Delete(json);
        return send_error(conn, 400, "Missing password field");
    }

    const char *password = pw_item->valuestring;

    /* Validate password has more than 4 words */
    int word_count = 0;
    int in_word = 0;
    for (int i = 0; password[i]; i++) {
        if (isalnum((unsigned char)password[i]) || password[i] == '_') {
            if (!in_word) {
                word_count++;
                in_word = 1;
            }
        } else {
            in_word = 0;
        }
    }
    if (word_count <= 4) {
        cJSON_Delete(json);
        return send_error(conn, 400, "Password must contain more than 4 words");
    }

    Wallet *wallet = operator_create_wallet(srv->operator_, password);
    cJSON_Delete(json);

    if (!wallet) {
        return send_error(conn, 500, "Failed to create wallet");
    }

    char *out = project_wallet_json(wallet);
    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /operator/wallets/{walletId}
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_wallet(Server *srv, struct MHD_Connection *conn,
                                         const char *walletId) {
    Wallet *wallet = operator_get_wallet_by_id(srv->operator_, walletId);
    if (!wallet) {
        char err[256];
        snprintf(err, sizeof(err), "Wallet not found with id '%s'", walletId);
        return send_error(conn, 404, err);
    }

    char *out = project_wallet_json(wallet);
    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /operator/wallets/{walletId}/addresses
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_wallet_addresses(Server *srv, struct MHD_Connection *conn,
                                                   const char *walletId) {
    int count = 0;
    char **addresses = operator_get_addresses(srv->operator_, walletId, &count);
    if (!addresses) {
        char err[256];
        snprintf(err, sizeof(err), "Wallet not found with id '%s'", walletId);
        return send_error(conn, 400, err);
    }

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(addresses[i]));
    }
    free(addresses); /* free array only, not the strings (owned by wallet) */

    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: POST /operator/wallets/{walletId}/addresses
 * Requires: password header
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_post_wallet_address(Server *srv, struct MHD_Connection *conn,
                                                  const char *walletId) {
    const char *password = MHD_lookup_connection_value(conn, MHD_HEADER_KIND, "password");
    if (!password) {
        return send_error(conn, 401, "Wallet's password is missing.");
    }

    /* Hash the password and compare with wallet */
    char passwordHash[65];
    crypto_sha256_hex(password, strlen(password), passwordHash);

    if (!operator_check_wallet_password(srv->operator_, walletId, passwordHash)) {
        char err[256];
        snprintf(err, sizeof(err), "Invalid password for wallet '%s'", walletId);
        return send_error(conn, 403, err);
    }

    char *new_address = operator_generate_address(srv->operator_, walletId);
    if (!new_address) {
        char err[256];
        snprintf(err, sizeof(err), "Failed to generate address for wallet '%s'", walletId);
        return send_error(conn, 400, err);
    }

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "address", new_address);
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);

    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: POST /operator/wallets/{walletId}/transactions/pledge
 * Body: { fromAddress, goalId, goalAddress, goalAmount, amount, changeAddress }
 * Requires: password header
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_post_pledge(Server *srv, struct MHD_Connection *conn,
                                          const char *walletId, const char *body) {
    const char *password = MHD_lookup_connection_value(conn, MHD_HEADER_KIND, "password");
    if (!password) {
        return send_error(conn, 401, "Wallet's password is missing.");
    }

    char passwordHash[65];
    crypto_sha256_hex(password, strlen(password), passwordHash);

    if (!operator_check_wallet_password(srv->operator_, walletId, passwordHash)) {
        char err[256];
        snprintf(err, sizeof(err), "Invalid password for wallet '%s'", walletId);
        return send_error(conn, 403, err);
    }

    if (!body || !*body) {
        return send_error(conn, 400, "Empty request body");
    }

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(conn, 400, "Invalid JSON");
    }

    cJSON *fromAddr_j  = cJSON_GetObjectItemCaseSensitive(json, "fromAddress");
    cJSON *goalId_j    = cJSON_GetObjectItemCaseSensitive(json, "goalId");
    cJSON *goalAddr_j  = cJSON_GetObjectItemCaseSensitive(json, "goalAddress");
    cJSON *goalAmt_j   = cJSON_GetObjectItemCaseSensitive(json, "goalAmount");
    cJSON *amount_j    = cJSON_GetObjectItemCaseSensitive(json, "amount");
    cJSON *changeAddr_j = cJSON_GetObjectItemCaseSensitive(json, "changeAddress");

    if (!fromAddr_j || !cJSON_IsString(fromAddr_j) ||
        !goalId_j   || !cJSON_IsString(goalId_j) ||
        !goalAddr_j || !cJSON_IsString(goalAddr_j) ||
        !goalAmt_j  || !cJSON_IsNumber(goalAmt_j) ||
        !amount_j   || !cJSON_IsNumber(amount_j)) {
        cJSON_Delete(json);
        return send_error(conn, 400, "Missing required pledge fields");
    }

    const char *fromAddress  = fromAddr_j->valuestring;
    const char *goalId       = goalId_j->valuestring;
    const char *goalAddress  = goalAddr_j->valuestring;
    int64_t goalAmount       = (int64_t)goalAmt_j->valuedouble;
    int64_t amount           = (int64_t)amount_j->valuedouble;
    const char *changeAddress = (changeAddr_j && cJSON_IsString(changeAddr_j))
                                ? changeAddr_j->valuestring
                                : fromAddress;

    Transaction *tx = operator_create_pledge_tx(
        srv->operator_, walletId, fromAddress, goalId, goalAddress,
        goalAmount, amount, changeAddress);

    if (!tx) {
        cJSON_Delete(json);
        return send_error(conn, 400, "Failed to create pledge transaction");
    }

    /* Validate the transaction */
    char err_buf[512];
    if (transaction_check(tx, err_buf, sizeof(err_buf)) != 0) {
        transaction_free(tx);
        cJSON_Delete(json);
        return send_error(conn, 400, err_buf);
    }

    /* Add to blockchain */
    int rc = blockchain_add_transaction(srv->blockchain, tx, 1);
    if (!rc) {
        transaction_free(tx);
        cJSON_Delete(json);
        return send_error(conn, 400, "Failed to add pledge transaction to blockchain");
    }

    char *out = json_serialize_transaction(tx);
    cJSON_Delete(json);
    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /operator/{addressId}/balance
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_balance(Server *srv, struct MHD_Connection *conn,
                                          const char *addressId) {
    int64_t balance = operator_get_balance(srv->operator_, addressId);

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "balance", (double)balance);
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);

    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /node/peers
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_peers(Server *srv, struct MHD_Connection *conn) {
    int count = 0;
    Peer *peers = node_get_peers(srv->node, &count);

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *peer_obj = cJSON_CreateObject();
        cJSON_AddStringToObject(peer_obj, "url", peers[i].url);
        cJSON_AddItemToArray(arr, peer_obj);
    }

    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (peers) free(peers);

    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: POST /node/peers
 * Body: { "url": "http://..." }
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_post_peer(Server *srv, struct MHD_Connection *conn,
                                        const char *body) {
    if (!body || !*body) {
        return send_error(conn, 400, "Empty request body");
    }

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(conn, 400, "Invalid JSON");
    }

    cJSON *url_item = cJSON_GetObjectItemCaseSensitive(json, "url");
    if (!url_item || !cJSON_IsString(url_item)) {
        cJSON_Delete(json);
        return send_error(conn, 400, "Missing url field");
    }

    const char *peer_url = url_item->valuestring;
    int rc = node_connect_to_peer(srv->node, peer_url);
    (void)rc;

    /* Return the peer back */
    cJSON *result = cJSON_CreateObject();
    cJSON_AddStringToObject(result, "url", peer_url);
    char *out = cJSON_PrintUnformatted(result);
    cJSON_Delete(result);
    cJSON_Delete(json);

    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /node/transactions/{transactionId}/confirmations
 * Simplified: just check locally if the transaction is in the blockchain.
 * Returns 1 if found, 0 if not.
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_confirmations(Server *srv, struct MHD_Connection *conn,
                                                const char *txId) {
    Block *block = blockchain_get_transaction_from_blocks(srv->blockchain, txId);
    int confirmations = block ? 1 : 0;

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "confirmations", confirmations);
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);

    return send_json_response(conn, 200, out);
}

/* ---------------------------------------------------------------------------
 * Route: POST /miner/mine
 * Body: { "rewardAddress": "...", "feeAddress": "..." }
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_mine(Server *srv, struct MHD_Connection *conn,
                                   const char *body) {
    if (!body || !*body) {
        return send_error(conn, 400, "Empty request body");
    }

    cJSON *json = cJSON_Parse(body);
    if (!json) {
        return send_error(conn, 400, "Invalid JSON");
    }

    cJSON *reward_item = cJSON_GetObjectItemCaseSensitive(json, "rewardAddress");
    cJSON *fee_item    = cJSON_GetObjectItemCaseSensitive(json, "feeAddress");

    if (!reward_item || !cJSON_IsString(reward_item)) {
        cJSON_Delete(json);
        return send_error(conn, 400, "Missing rewardAddress");
    }

    const char *rewardAddress = reward_item->valuestring;
    const char *feeAddress    = (fee_item && cJSON_IsString(fee_item))
                                ? fee_item->valuestring
                                : rewardAddress;

    Block *new_block = miner_mine(srv->miner, rewardAddress, feeAddress);
    if (!new_block) {
        cJSON_Delete(json);
        return send_error(conn, 409,
            "A new block were added before we were able to mine one");
    }

    /* Add the mined block to the blockchain */
    int rc = blockchain_add_block(srv->blockchain, new_block, 1);
    if (!rc) {
        block_free(new_block);
        cJSON_Delete(json);
        return send_error(conn, 409,
            "A new block were added before we were able to mine one");
    }

    char *out = json_serialize_block(new_block);
    cJSON_Delete(json);
    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: POST /fountain/mine
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_fountain_mine(Server *srv, struct MHD_Connection *conn) {
    Block *new_block = miner_fountain_mine(srv->miner);
    if (!new_block) {
        return send_error(conn, 409,
            "A new block were added before we were able to mine one");
    }

    int rc = blockchain_add_block(srv->blockchain, new_block, 1);
    if (!rc) {
        block_free(new_block);
        return send_error(conn, 409,
            "A new block were added before we were able to mine one");
    }

    char *out = json_serialize_block(new_block);
    return send_json_response(conn, 201, out);
}

/* ---------------------------------------------------------------------------
 * Route: GET /fountain
 * --------------------------------------------------------------------------- */
static enum MHD_Result handle_get_fountain(Server *srv, struct MHD_Connection *conn) {
    const char *pub = miner_get_fountain_public(srv->miner);
    const char *sec = miner_get_fountain_secret(srv->miner);

    if (!pub || !sec) {
        return send_error(conn, 404,
            "No fountain keypair available. Mine a fountain block first.");
    }

    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "publicKey", pub);
    cJSON_AddStringToObject(obj, "secretKey", sec);
    char *out = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);

    return send_json_response(conn, 200, out);
}

/* ===========================================================================
 * Main request handler (libmicrohttpd callback)
 * =========================================================================== */
static void request_completed(void *cls, struct MHD_Connection *connection,
                              void **con_cls, enum MHD_RequestTerminationCode toe) {
    (void)cls;
    (void)connection;
    (void)toe;

    ConnectionContext *ctx = (ConnectionContext *)*con_cls;
    if (ctx) {
        free(ctx->data);
        free(ctx);
    }
    *con_cls = NULL;
}

static enum MHD_Result request_handler(void *cls, struct MHD_Connection *connection,
                                       const char *url, const char *method,
                                       const char *version,
                                       const char *upload_data,
                                       size_t *upload_data_size,
                                       void **con_cls) {
    (void)version;

    Server *srv = (Server *)cls;

    /* First call for this connection: allocate context */
    if (*con_cls == NULL) {
        ConnectionContext *ctx = calloc(1, sizeof(ConnectionContext));
        if (!ctx) return MHD_NO;
        *con_cls = ctx;
        return MHD_YES;
    }

    ConnectionContext *ctx = (ConnectionContext *)*con_cls;

    /* Accumulate upload data for POST/PUT requests */
    if (*upload_data_size > 0) {
        size_t new_size = ctx->size + *upload_data_size;
        if (new_size > MAX_UPLOAD_SIZE) {
            return send_error(connection, 413, "Request body too large");
        }
        if (new_size >= ctx->cap) {
            size_t new_cap = (new_size + 1) * 2;
            char *new_data = realloc(ctx->data, new_cap);
            if (!new_data) return MHD_NO;
            ctx->data = new_data;
            ctx->cap = new_cap;
        }
        memcpy(ctx->data + ctx->size, upload_data, *upload_data_size);
        ctx->size = new_size;
        ctx->data[ctx->size] = '\0';
        *upload_data_size = 0;
        return MHD_YES;
    }

    /* All upload data received - dispatch the request */
    const char *body = ctx->data;

    LOG_DEBUG("HTTP %s %s", method, url);

    /* Parse URL segments */
    char *segments[MAX_SEGMENTS];
    int seg_count = parse_segments(url, segments, MAX_SEGMENTS);

    enum MHD_Result result = MHD_NO;

    /* ---- Route dispatch ---- */

    if (seg_count == 0) {
        result = send_error(connection, 404, "Not found");
        goto done;
    }

    /* /blockchain/... */
    if (strcmp(segments[0], "blockchain") == 0) {

        /* /blockchain/blocks */
        if (seg_count >= 2 && strcmp(segments[1], "blocks") == 0) {

            if (seg_count == 2 && strcmp(method, "GET") == 0) {
                /* GET /blockchain/blocks */
                result = handle_get_blocks(srv, connection);
                goto done;
            }

            if (seg_count == 3 && strcmp(segments[2], "latest") == 0) {
                if (strcmp(method, "GET") == 0) {
                    /* GET /blockchain/blocks/latest */
                    result = handle_get_latest_block(srv, connection);
                    goto done;
                }
                if (strcmp(method, "PUT") == 0) {
                    /* PUT /blockchain/blocks/latest */
                    result = handle_put_latest_block(srv, connection, body);
                    goto done;
                }
            }

            /* /blockchain/blocks/transactions/{transactionId} */
            if (seg_count == 4 && strcmp(segments[2], "transactions") == 0) {
                if (strcmp(method, "GET") == 0 && is_hex64(segments[3])) {
                    result = handle_get_tx_from_blocks(srv, connection, segments[3]);
                    goto done;
                }
            }

            /* /blockchain/blocks/{hash} or /blockchain/blocks/{index} */
            if (seg_count == 3) {
                if (strcmp(method, "GET") == 0) {
                    if (is_hex64(segments[2])) {
                        result = handle_get_block_by_hash(srv, connection, segments[2]);
                        goto done;
                    }
                    if (is_numeric(segments[2])) {
                        result = handle_get_block_by_index(srv, connection, segments[2]);
                        goto done;
                    }
                }
            }
        }

        /* /blockchain/transactions */
        if (seg_count >= 2 && strcmp(segments[1], "transactions") == 0) {
            if (seg_count == 2 && strcmp(method, "GET") == 0) {
                /* GET /blockchain/transactions */
                result = handle_get_transactions(srv, connection);
                goto done;
            }
            if (seg_count == 2 && strcmp(method, "POST") == 0) {
                /* POST /blockchain/transactions */
                result = handle_post_transaction(srv, connection, body);
                goto done;
            }
            /* GET /blockchain/transactions/unspent?address=... */
            if (seg_count == 3 && strcmp(segments[2], "unspent") == 0
                && strcmp(method, "GET") == 0) {
                result = handle_get_unspent(srv, connection);
                goto done;
            }
        }

        /* /blockchain/pledges/{goalId} */
        if (seg_count == 3 && strcmp(segments[1], "pledges") == 0
            && strcmp(method, "GET") == 0) {
            result = handle_get_pledges(srv, connection, segments[2]);
            goto done;
        }
    }

    /* /operator/... */
    if (strcmp(segments[0], "operator") == 0) {

        /* /operator/wallets */
        if (seg_count >= 2 && strcmp(segments[1], "wallets") == 0) {

            if (seg_count == 2 && strcmp(method, "GET") == 0) {
                /* GET /operator/wallets */
                result = handle_get_wallets(srv, connection);
                goto done;
            }

            if (seg_count == 2 && strcmp(method, "POST") == 0) {
                /* POST /operator/wallets */
                result = handle_post_wallet(srv, connection, body);
                goto done;
            }

            /* /operator/wallets/{walletId} */
            if (seg_count == 3 && strcmp(method, "GET") == 0) {
                result = handle_get_wallet(srv, connection, segments[2]);
                goto done;
            }

            /* /operator/wallets/{walletId}/addresses */
            if (seg_count == 4 && strcmp(segments[3], "addresses") == 0) {
                if (strcmp(method, "GET") == 0) {
                    result = handle_get_wallet_addresses(srv, connection, segments[2]);
                    goto done;
                }
                if (strcmp(method, "POST") == 0) {
                    result = handle_post_wallet_address(srv, connection, segments[2]);
                    goto done;
                }
            }

            /* /operator/wallets/{walletId}/transactions/pledge */
            if (seg_count == 5
                && strcmp(segments[3], "transactions") == 0
                && strcmp(segments[4], "pledge") == 0
                && strcmp(method, "POST") == 0) {
                result = handle_post_pledge(srv, connection, segments[2], body);
                goto done;
            }
        }

        /* /operator/{addressId}/balance */
        if (seg_count == 3 && strcmp(segments[2], "balance") == 0
            && strcmp(method, "GET") == 0) {
            result = handle_get_balance(srv, connection, segments[1]);
            goto done;
        }
    }

    /* /node/... */
    if (strcmp(segments[0], "node") == 0) {

        /* /node/peers */
        if (seg_count == 2 && strcmp(segments[1], "peers") == 0) {
            if (strcmp(method, "GET") == 0) {
                result = handle_get_peers(srv, connection);
                goto done;
            }
            if (strcmp(method, "POST") == 0) {
                result = handle_post_peer(srv, connection, body);
                goto done;
            }
        }

        /* /node/transactions/{transactionId}/confirmations */
        if (seg_count == 4
            && strcmp(segments[1], "transactions") == 0
            && strcmp(segments[3], "confirmations") == 0
            && strcmp(method, "GET") == 0) {
            result = handle_get_confirmations(srv, connection, segments[2]);
            goto done;
        }
    }

    /* /miner/... */
    if (strcmp(segments[0], "miner") == 0) {

        /* POST /miner/mine */
        if (seg_count == 2 && strcmp(segments[1], "mine") == 0
            && strcmp(method, "POST") == 0) {
            result = handle_mine(srv, connection, body);
            goto done;
        }
    }

    /* /fountain/... */
    if (strcmp(segments[0], "fountain") == 0) {

        /* POST /fountain/mine */
        if (seg_count == 2 && strcmp(segments[1], "mine") == 0
            && strcmp(method, "POST") == 0) {
            result = handle_fountain_mine(srv, connection);
            goto done;
        }

        /* GET /fountain */
        if (seg_count == 1 && strcmp(method, "GET") == 0) {
            result = handle_get_fountain(srv, connection);
            goto done;
        }
    }

    /* No route matched */
    result = send_error(connection, 404, "Not found");

done:
    free_segments(segments, seg_count);
    return result;
}

/* ===========================================================================
 * Public API
 * =========================================================================== */

Server *server_create(struct Node *node, Blockchain *bc, Operator *op, Miner *m) {
    Server *srv = calloc(1, sizeof(Server));
    if (!srv) return NULL;

    srv->blockchain = bc;
    srv->operator_ = op;
    srv->miner = m;
    srv->node = node;
    srv->daemon = NULL;
    srv->port = 0;
    srv->host[0] = '\0';

    return srv;
}

int server_start(Server *srv, const char *host, int port) {
    if (!srv) return -1;

    strncpy(srv->host, host, sizeof(srv->host) - 1);
    srv->host[sizeof(srv->host) - 1] = '\0';
    srv->port = port;

    srv->daemon = MHD_start_daemon(
        MHD_USE_SELECT_INTERNALLY,
        (uint16_t)port,
        NULL, NULL,                          /* accept policy callback */
        &request_handler, srv,               /* default handler */
        MHD_OPTION_NOTIFY_COMPLETED, &request_completed, NULL,
        MHD_OPTION_END);

    if (!srv->daemon) {
        LOG_ERROR("Failed to start HTTP server on %s:%d", host, port);
        return -1;
    }

    LOG_INFO("Listening http on port: %d, to access the API documentation go to http://%s:%d/api-docs/",
             port, host, port);

    return 0;
}

void server_stop(Server *srv) {
    if (!srv || !srv->daemon) return;

    MHD_stop_daemon(srv->daemon);
    srv->daemon = NULL;
    LOG_INFO("Closing http");
}

void server_free(Server *srv) {
    if (!srv) return;
    server_stop(srv);
    free(srv);
}
