#ifndef ERRATA_SERVER_H
#define ERRATA_SERVER_H

#include "blockchain/blockchain.h"
#include "operator/operator.h"
#include "miner/miner.h"
#include "node/node.h"
#include <microhttpd.h>

typedef struct {
    struct MHD_Daemon *daemon;
    Blockchain *blockchain;
    Operator *operator_;
    Miner *miner;
    struct Node *node;
    char host[256];
    int port;
} Server;

Server *server_create(struct Node *node, Blockchain *bc, Operator *op, Miner *m);
int server_start(Server *srv, const char *host, int port);
void server_stop(Server *srv);
void server_free(Server *srv);

#endif
