#include "node/node.h"
#include "blockchain/block.h"
#include "blockchain/blockchain.h"
#include "blockchain/transaction.h"
#include "json/json_serialize.h"
#include "util/log.h"
#include "cJSON.h"

#include <curl/curl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* -------------------------------------------------------------------------
 * HTTP helpers using libcurl
 * ------------------------------------------------------------------------- */

struct Response {
    char *data;
    size_t size;
};

static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp) {
    struct Response *resp = (struct Response *)userp;
    size_t total = size * nmemb;
    char *tmp = realloc(resp->data, resp->size + total + 1);
    if (!tmp) return 0;
    resp->data = tmp;
    memcpy(resp->data + resp->size, contents, total);
    resp->size += total;
    resp->data[resp->size] = '\0';
    return total;
}

static char *http_get(const char *url) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;

    struct Response resp = {NULL, 0};
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        free(resp.data);
        return NULL;
    }
    return resp.data;
}

static char *http_request(const char *url, const char *method, const char *body) {
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;

    struct Response resp = {NULL, 0};
    curl_easy_setopt(curl, CURLOPT_URL, url);

    if (strcmp(method, "PUT") == 0) {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
    } else {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
    }

    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

    CURLcode res = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK) {
        free(resp.data);
        return NULL;
    }
    return resp.data;
}

/* -------------------------------------------------------------------------
 * Blockchain event callbacks
 *
 * These are invoked by the blockchain when blocks/transactions are added
 * or the chain is replaced. The context pointer is the Node*.
 * ------------------------------------------------------------------------- */

static void on_block_added(void *ctx, Block *block) {
    Node *node = (Node *)ctx;
    LOG_INFO("Block added event -> broadcasting to %d peers", node->num_peers);
    node_broadcast_block(node, block);
}

static void on_tx_added(void *ctx, Transaction *tx) {
    Node *node = (Node *)ctx;
    LOG_INFO("Transaction added event -> broadcasting to %d peers", node->num_peers);
    node_broadcast_transaction(node, tx);
}

static void on_chain_replaced(void *ctx, Block *block) {
    Node *node = (Node *)ctx;
    LOG_INFO("Chain replaced event -> broadcasting latest block to %d peers", node->num_peers);
    node_broadcast_block(node, block);
}

/* -------------------------------------------------------------------------
 * node_hook_blockchain
 * Register event callbacks on the blockchain so that new blocks and
 * transactions are automatically broadcast to peers.
 * ------------------------------------------------------------------------- */
void node_hook_blockchain(Node *node) {
    if (!node || !node->blockchain) return;

    node->blockchain->on_block_added = on_block_added;
    node->blockchain->on_block_added_ctx = node;

    node->blockchain->on_tx_added = on_tx_added;
    node->blockchain->on_tx_added_ctx = node;

    node->blockchain->on_chain_replaced = on_chain_replaced;
    node->blockchain->on_chain_replaced_ctx = node;
}

/* -------------------------------------------------------------------------
 * Internal: check if a peer URL is already in the peers list
 * ------------------------------------------------------------------------- */
static int has_peer(const Node *node, const char *url) {
    for (int i = 0; i < node->num_peers; i++) {
        if (strcmp(node->peers[i].url, url) == 0) {
            return 1;
        }
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Internal: build our own URL from host and port
 * ------------------------------------------------------------------------- */
static void build_self_url(const Node *node, char *buf, size_t buf_size) {
    snprintf(buf, buf_size, "http://%s:%d", node->host, node->port);
}

/* -------------------------------------------------------------------------
 * Internal: add a peer to the peers array (does not check duplicates)
 * ------------------------------------------------------------------------- */
static void add_peer(Node *node, const char *url) {
    if (node->num_peers >= node->peers_cap) {
        node->peers_cap = node->peers_cap ? node->peers_cap * 2 : 8;
        node->peers = realloc(node->peers, node->peers_cap * sizeof(Peer));
    }
    memset(&node->peers[node->num_peers], 0, sizeof(Peer));
    snprintf(node->peers[node->num_peers].url, sizeof(node->peers[node->num_peers].url),
             "%s", url);
    node->num_peers++;
}

/* -------------------------------------------------------------------------
 * Internal: fetch and add pending transactions from a peer
 * ------------------------------------------------------------------------- */
static void sync_pending_transactions(Node *node, const Peer *peer) {
    char url[1024];
    snprintf(url, sizeof(url), "%s/blockchain/transactions", peer->url);

    char *resp = http_get(url);
    if (!resp) {
        LOG_WARN("Failed to get pending transactions from %s", peer->url);
        return;
    }

    cJSON *arr = cJSON_Parse(resp);
    free(resp);
    if (!arr || !cJSON_IsArray(arr)) {
        cJSON_Delete(arr);
        return;
    }

    int count = cJSON_GetArraySize(arr);
    for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_GetArrayItem(arr, i);
        Transaction *tx = transaction_from_json(item);
        if (tx) {
            /* Add without emitting callbacks (avoid re-broadcast loops) */
            if (!blockchain_add_transaction(node->blockchain, tx, 0)) {
                LOG_DEBUG("Synced transaction '%s' rejected or duplicate", tx->id);
            }
            transaction_free(tx);
        }
    }

    cJSON_Delete(arr);
}

/* -------------------------------------------------------------------------
 * node_create
 * Allocate and initialize a Node. Hook blockchain events and connect to
 * the initial set of peers.
 * ------------------------------------------------------------------------- */
Node *node_create(const char *host, int port, const char **peer_urls, int num_peers,
                  Blockchain *bc) {
    Node *node = calloc(1, sizeof(Node));
    if (!node) return NULL;

    snprintf(node->host, sizeof(node->host), "%s", host);
    node->port = port;
    node->blockchain = bc;

    /* Initialize peers array */
    node->peers_cap = (num_peers > 8) ? num_peers * 2 : 8;
    node->peers = calloc(node->peers_cap, sizeof(Peer));
    node->num_peers = 0;

    /* Hook blockchain events */
    node_hook_blockchain(node);

    /* Connect to initial peers */
    for (int i = 0; i < num_peers; i++) {
        if (peer_urls[i]) {
            node_connect_to_peer(node, peer_urls[i]);
        }
    }

    LOG_INFO("Node created at %s:%d with %d peer(s)", host, port, node->num_peers);

    return node;
}

/* -------------------------------------------------------------------------
 * node_free
 * Clean up and free the Node. Does NOT free the blockchain (owned externally).
 * ------------------------------------------------------------------------- */
void node_free(Node *node) {
    if (!node) return;

    /* Unhook callbacks so the blockchain does not call into freed memory */
    if (node->blockchain) {
        if (node->blockchain->on_block_added_ctx == node) {
            node->blockchain->on_block_added = NULL;
            node->blockchain->on_block_added_ctx = NULL;
        }
        if (node->blockchain->on_tx_added_ctx == node) {
            node->blockchain->on_tx_added = NULL;
            node->blockchain->on_tx_added_ctx = NULL;
        }
        if (node->blockchain->on_chain_replaced_ctx == node) {
            node->blockchain->on_chain_replaced = NULL;
            node->blockchain->on_chain_replaced_ctx = NULL;
        }
    }

    free(node->peers);
    free(node);
}

/* -------------------------------------------------------------------------
 * node_connect_to_peer
 * Add a new peer if not already connected and not self. Notify the peer
 * of our existence, then sync the latest block and pending transactions.
 * Returns 1 on success, 0 if already connected or is self.
 * ------------------------------------------------------------------------- */
int node_connect_to_peer(Node *node, const char *peer_url) {
    if (!node || !peer_url) return 0;

    /* Check not self */
    char self_url[512];
    build_self_url(node, self_url, sizeof(self_url));
    if (strcmp(peer_url, self_url) == 0) {
        LOG_DEBUG("Skipping connection to self (%s)", peer_url);
        return 0;
    }

    /* Check not already connected */
    if (has_peer(node, peer_url)) {
        LOG_DEBUG("Already connected to peer %s", peer_url);
        return 0;
    }

    /* Add to our peers list */
    add_peer(node, peer_url);
    LOG_INFO("Connected to peer: %s", peer_url);

    /* Send our URL to the peer: POST {peer_url}/node/peers */
    {
        char url[1024];
        snprintf(url, sizeof(url), "%s/node/peers", peer_url);

        /* Build body: {"url":"http://host:port"} */
        char body[1024];
        snprintf(body, sizeof(body), "{\"url\":\"%s\"}", self_url);

        char *resp = http_request(url, "POST", body);
        free(resp); /* We don't need the response */
    }

    /* Init connection: get latest block from peer */
    Peer peer;
    memset(&peer, 0, sizeof(peer));
    snprintf(peer.url, sizeof(peer.url), "%s", peer_url);

    node_get_latest_block(node, &peer);

    /* Sync pending transactions from peer */
    sync_pending_transactions(node, &peer);

    /* Broadcast new peer to all other existing peers */
    for (int i = 0; i < node->num_peers; i++) {
        if (strcmp(node->peers[i].url, peer_url) == 0) continue;

        char url[1024];
        snprintf(url, sizeof(url), "%s/node/peers", node->peers[i].url);

        char body[1024];
        snprintf(body, sizeof(body), "{\"url\":\"%s\"}", peer_url);

        char *resp = http_request(url, "POST", body);
        free(resp);
    }

    return 1;
}

/* -------------------------------------------------------------------------
 * node_check_received_block
 * Check a block received from a peer or PUT endpoint.
 *
 * Returns:
 *   1  = block was added to our chain
 *   0  = no action needed (we already have this or a later block)
 *  -1  = we are behind and need the full chain from peers
 * ------------------------------------------------------------------------- */
int node_check_received_block(Node *node, Block *block) {
    if (!node || !block) return 0;

    Block *latest = blockchain_get_last_block(node->blockchain);
    if (!latest) return 0;

    /* If received block index is not ahead of our latest, ignore it */
    if (block->index <= latest->index) {
        LOG_DEBUG("Received block #%d <= our latest #%d, no action",
                  block->index, latest->index);
        return 0;
    }

    /* If our latest hash matches the received block's previousHash,
     * the block extends our chain directly */
    if (strcmp(latest->hash, block->previousHash) == 0) {
        LOG_INFO("Received block #%d extends our chain, adding", block->index);
        if (blockchain_add_block(node->blockchain, block, 1)) {
            return 1;
        }
        /* Block failed validation but hash chain was correct;
         * treat as no action rather than requesting full chain */
        return 0;
    }

    /* Otherwise we have a gap: request the full chain from all peers */
    LOG_INFO("Received block #%d but previousHash mismatch, requesting full chain",
             block->index);
    for (int i = 0; i < node->num_peers; i++) {
        node_get_blocks(node, &node->peers[i]);
    }
    return -1;
}

/* -------------------------------------------------------------------------
 * node_get_latest_block
 * Fetch the latest block from a peer and process it.
 * ------------------------------------------------------------------------- */
void node_get_latest_block(Node *node, const Peer *peer) {
    if (!node || !peer) return;

    char url[1024];
    snprintf(url, sizeof(url), "%s/blockchain/blocks/latest", peer->url);

    char *resp = http_get(url);
    if (!resp) {
        LOG_WARN("Failed to get latest block from %s", peer->url);
        return;
    }

    cJSON *json = cJSON_Parse(resp);
    free(resp);
    if (!json) {
        LOG_WARN("Failed to parse latest block JSON from %s", peer->url);
        return;
    }

    Block *block = block_from_json(json);
    cJSON_Delete(json);
    if (!block) {
        LOG_WARN("Failed to deserialize latest block from %s", peer->url);
        return;
    }

    LOG_DEBUG("Got latest block #%d from %s", block->index, peer->url);
    node_check_received_block(node, block);
    block_free(block);
}

/* -------------------------------------------------------------------------
 * Internal: comparison function for sorting blocks by index
 * ------------------------------------------------------------------------- */
static int block_index_cmp(const void *a, const void *b) {
    const Block *ba = *(const Block *const *)a;
    const Block *bb = *(const Block *const *)b;
    if (ba->index < bb->index) return -1;
    if (ba->index > bb->index) return 1;
    return 0;
}

/* -------------------------------------------------------------------------
 * node_get_blocks
 * Fetch all blocks from a peer and attempt to integrate them.
 *
 * Logic (matching the JS implementation):
 *   - Parse response as Block array, sort by index
 *   - If last received index <= our latest index: no action
 *   - If our latest hash == received block's previousHash at boundary: append
 *   - Else if only 1 block received: broadcast getBlocks to all peers
 *   - Else: replace entire chain
 * ------------------------------------------------------------------------- */
void node_get_blocks(Node *node, const Peer *peer) {
    if (!node || !peer) return;

    char url[1024];
    snprintf(url, sizeof(url), "%s/blockchain/blocks", peer->url);

    char *resp = http_get(url);
    if (!resp) {
        LOG_WARN("Failed to get blocks from %s", peer->url);
        return;
    }

    cJSON *arr = cJSON_Parse(resp);
    free(resp);
    if (!arr || !cJSON_IsArray(arr)) {
        LOG_WARN("Failed to parse blocks JSON from %s", peer->url);
        cJSON_Delete(arr);
        return;
    }

    int count = cJSON_GetArraySize(arr);
    if (count == 0) {
        cJSON_Delete(arr);
        return;
    }

    /* Parse all blocks */
    Block **received = calloc(count, sizeof(Block *));
    int received_count = 0;
    for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_GetArrayItem(arr, i);
        Block *block = block_from_json(item);
        if (block) {
            received[received_count++] = block;
        }
    }
    cJSON_Delete(arr);

    if (received_count == 0) {
        free(received);
        return;
    }

    /* Sort by index */
    qsort(received, received_count, sizeof(Block *), block_index_cmp);

    Block *latest = blockchain_get_last_block(node->blockchain);
    Block *last_received = received[received_count - 1];

    if (!latest || last_received->index <= latest->index) {
        /* Our chain is at least as long; no action */
        LOG_DEBUG("Received chain from %s (last #%d) not longer than ours (#%d)",
                  peer->url, last_received->index, latest ? latest->index : -1);
        goto cleanup;
    }

    /* Check if we can simply append: our latest hash == the next block's previousHash */
    if (latest && strcmp(latest->hash, received[received_count - 1]->previousHash) == 0) {
        /* The last received block directly extends our chain */
        LOG_INFO("Appending block #%d from %s", last_received->index, peer->url);
        blockchain_add_block(node->blockchain, last_received, 1);
    } else if (received_count == 1) {
        /* Only one block received but it doesn't fit; ask all peers for their full chains */
        LOG_INFO("Single block from %s doesn't fit, requesting chains from all peers",
                 peer->url);
        for (int i = 0; i < node->num_peers; i++) {
            if (strcmp(node->peers[i].url, peer->url) != 0) {
                node_get_blocks(node, &node->peers[i]);
            }
        }
    } else {
        /* Multiple blocks: replace entire chain */
        LOG_INFO("Replacing chain with %d blocks from %s", received_count, peer->url);
        blockchain_replace_chain(node->blockchain, received, received_count);
    }

cleanup:
    for (int i = 0; i < received_count; i++) {
        block_free(received[i]);
    }
    free(received);
}

/* -------------------------------------------------------------------------
 * node_broadcast_block
 * Serialize a block and PUT it to all peers at /blockchain/blocks/latest.
 * ------------------------------------------------------------------------- */
void node_broadcast_block(Node *node, Block *block) {
    if (!node || !block) return;

    char *body = json_serialize_block(block);
    if (!body) return;

    for (int i = 0; i < node->num_peers; i++) {
        char url[1024];
        snprintf(url, sizeof(url), "%s/blockchain/blocks/latest", node->peers[i].url);

        LOG_DEBUG("Broadcasting block #%d to %s", block->index, node->peers[i].url);
        char *resp = http_request(url, "PUT", body);
        free(resp);
    }

    free(body);
}

/* -------------------------------------------------------------------------
 * node_broadcast_transaction
 * Serialize a transaction and POST it to all peers at /blockchain/transactions.
 * ------------------------------------------------------------------------- */
void node_broadcast_transaction(Node *node, Transaction *tx) {
    if (!node || !tx) return;

    char *body = json_serialize_transaction(tx);
    if (!body) return;

    for (int i = 0; i < node->num_peers; i++) {
        char url[1024];
        snprintf(url, sizeof(url), "%s/blockchain/transactions", node->peers[i].url);

        LOG_DEBUG("Broadcasting transaction '%s' to %s", tx->id, node->peers[i].url);
        char *resp = http_request(url, "POST", body);
        free(resp);
    }

    free(body);
}

/* -------------------------------------------------------------------------
 * node_get_peers
 * Return a pointer to the peers array and its count.
 * The returned pointer is owned by the Node and must not be freed.
 * ------------------------------------------------------------------------- */
Peer *node_get_peers(Node *node, int *count) {
    if (!node) {
        if (count) *count = 0;
        return NULL;
    }
    if (count) *count = node->num_peers;
    return node->peers;
}

/* -------------------------------------------------------------------------
 * node_get_confirmations
 * Count how many peers have a given transaction in their blockchain.
 * Queries each peer's /blockchain/blocks endpoint and searches for the
 * transaction ID in their chain.
 * ------------------------------------------------------------------------- */
int node_get_confirmations(Node *node, const char *transaction_id) {
    if (!node || !transaction_id) return 0;

    int confirmations = 0;

    for (int i = 0; i < node->num_peers; i++) {
        char url[1024];
        snprintf(url, sizeof(url), "%s/blockchain/blocks", node->peers[i].url);

        char *resp = http_get(url);
        if (!resp) continue;

        cJSON *arr = cJSON_Parse(resp);
        free(resp);
        if (!arr || !cJSON_IsArray(arr)) {
            cJSON_Delete(arr);
            continue;
        }

        int found = 0;
        int count = cJSON_GetArraySize(arr);
        for (int b = 0; b < count && !found; b++) {
            cJSON *block_json = cJSON_GetArrayItem(arr, b);
            cJSON *txs = cJSON_GetObjectItem(block_json, "transactions");
            if (!txs || !cJSON_IsArray(txs)) continue;

            int num_txs = cJSON_GetArraySize(txs);
            for (int t = 0; t < num_txs; t++) {
                cJSON *tx_json = cJSON_GetArrayItem(txs, t);
                cJSON *id = cJSON_GetObjectItem(tx_json, "id");
                if (id && cJSON_IsString(id) &&
                    strcmp(id->valuestring, transaction_id) == 0) {
                    found = 1;
                    break;
                }
            }
        }

        if (found) confirmations++;
        cJSON_Delete(arr);
    }

    return confirmations;
}
