#ifndef ERRATA_NODE_H
#define ERRATA_NODE_H

#include "blockchain/blockchain.h"

typedef struct {
    char url[512];
} Peer;

typedef struct Node {
    char host[256];
    int port;
    Peer *peers;
    int num_peers;
    int peers_cap;
    Blockchain *blockchain;
} Node;

Node *node_create(const char *host, int port, const char **peer_urls, int num_peers, Blockchain *bc);
void node_free(Node *node);

/* Connect to a new peer */
int node_connect_to_peer(Node *node, const char *peer_url);

/* Check a received block (from peer or PUT endpoint) */
/* Returns: 1 = block added, 0 = no action, -1 = need full chain */
int node_check_received_block(Node *node, Block *block);

/* Sync: get latest block from peer */
void node_get_latest_block(Node *node, const Peer *peer);

/* Sync: get all blocks from peer */
void node_get_blocks(Node *node, const Peer *peer);

/* Broadcast latest block to all peers */
void node_broadcast_block(Node *node, Block *block);

/* Broadcast transaction to all peers */
void node_broadcast_transaction(Node *node, Transaction *tx);

/* Get peers list */
Peer *node_get_peers(Node *node, int *count);

/* Get confirmations count for a transaction */
int node_get_confirmations(Node *node, const char *transaction_id);

/* Hook blockchain events */
void node_hook_blockchain(Node *node);

#endif
