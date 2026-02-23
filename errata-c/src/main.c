#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <signal.h>
#include <unistd.h>
#include <curl/curl.h>

#include "config.h"
#include "util/log.h"
#include "blockchain/blockchain.h"
#include "operator/operator.h"
#include "miner/miner.h"
#include "node/node.h"
#include "server/server.h"

static volatile sig_atomic_t running = 1;

static void signal_handler(int sig) {
    (void)sig;
    running = 0;
}

static void print_usage(const char *prog) {
    fprintf(stderr, "Usage: %s [options]\n", prog);
    fprintf(stderr, "Options:\n");
    fprintf(stderr, "  -a, --host HOST      Bind address (default: localhost)\n");
    fprintf(stderr, "  -p, --port PORT      HTTP port (default: 3001)\n");
    fprintf(stderr, "  -l, --log-level N    Log level 0-7 (default: 6)\n");
    fprintf(stderr, "  --peers URL,...      Comma-separated peer URLs\n");
    fprintf(stderr, "  --name NAME          Node name (default: 1)\n");
    fprintf(stderr, "  --gpus MODE          GPU selection: 'all' (default), 'none', or\n");
    fprintf(stderr, "                       comma-separated device indices (e.g. '0,2')\n");
    fprintf(stderr, "  -h, --help           Show this help message\n");
    fprintf(stderr, "\n");
    fprintf(stderr, "Environment variables (command-line flags override these):\n");
    fprintf(stderr, "  HOST                 Bind address\n");
    fprintf(stderr, "  PORT / HTTP_PORT     HTTP port\n");
    fprintf(stderr, "  LOG_LEVEL            Log level 0-7\n");
    fprintf(stderr, "  PEERS                Comma-separated peer URLs\n");
    fprintf(stderr, "  NAME                 Node name\n");
    fprintf(stderr, "  GPUS                 GPU selection (same as --gpus)\n");
}

/* Parse a comma-separated string of peer URLs into an array.
 * Allocates the returned array and each individual URL string.
 * On output, *count is the number of peers.
 * Caller must free each string and the array itself. */
static char **parse_peers(const char *peers_str, int *count) {
    *count = 0;
    if (!peers_str || peers_str[0] == '\0') return NULL;

    /* First pass: count commas to determine number of peers */
    int num = 1;
    for (const char *p = peers_str; *p; p++) {
        if (*p == ',') num++;
    }

    char **urls = calloc(num, sizeof(char *));
    if (!urls) return NULL;

    /* Second pass: split by comma, trimming leading/trailing whitespace */
    const char *start = peers_str;
    int idx = 0;
    while (*start && idx < num) {
        /* Skip leading whitespace */
        while (*start == ' ' || *start == '\t') start++;

        /* Find end of this token (comma or end of string) */
        const char *end = start;
        while (*end && *end != ',') end++;

        /* Trim trailing whitespace */
        const char *tail = end - 1;
        while (tail >= start && (*tail == ' ' || *tail == '\t')) tail--;

        int len = (int)(tail - start + 1);
        if (len > 0) {
            urls[idx] = malloc(len + 1);
            if (urls[idx]) {
                memcpy(urls[idx], start, len);
                urls[idx][len] = '\0';
                idx++;
            }
        }

        /* Advance past the comma (or to end of string) */
        start = (*end == ',') ? end + 1 : end;
    }

    *count = idx;

    /* If no valid URLs were parsed, free and return NULL */
    if (idx == 0) {
        free(urls);
        return NULL;
    }

    return urls;
}

int main(int argc, char *argv[]) {
    const char *host = "localhost";
    int port = 3001;
    int log_level = 6;
    const char *name = "1";
    const char *peers_str = NULL;
    const char *gpus_str = NULL;

    /* Parse environment variables first (as the Node.js version does) */
    if (getenv("HOST"))      host = getenv("HOST");
    if (getenv("PORT"))      port = atoi(getenv("PORT"));
    if (getenv("HTTP_PORT")) port = atoi(getenv("HTTP_PORT"));
    if (getenv("LOG_LEVEL")) log_level = atoi(getenv("LOG_LEVEL"));
    if (getenv("PEERS"))     peers_str = getenv("PEERS");
    if (getenv("NAME"))      name = getenv("NAME");
    if (getenv("GPUS"))      gpus_str = getenv("GPUS");

    /* Command-line flags override environment variables */
    static struct option long_options[] = {
        {"host",      required_argument, 0, 'a'},
        {"port",      required_argument, 0, 'p'},
        {"log-level", required_argument, 0, 'l'},
        {"peers",     required_argument, 0, 'P'},
        {"name",      required_argument, 0, 'N'},
        {"gpus",      required_argument, 0, 'G'},
        {"help",      no_argument,       0, 'h'},
        {0, 0, 0, 0}
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "a:p:l:h", long_options, NULL)) != -1) {
        switch (opt) {
            case 'a': host = optarg; break;
            case 'p': port = atoi(optarg); break;
            case 'l': log_level = atoi(optarg); break;
            case 'P': peers_str = optarg; break;
            case 'N': name = optarg; break;
            case 'G': gpus_str = optarg; break;
            case 'h': print_usage(argv[0]); return 0;
            default:  print_usage(argv[0]); return 1;
        }
    }

    /* Initialize logging */
    log_init(name, log_level);

    /* Initialize libcurl globally (must happen before any threads) */
    curl_global_init(CURL_GLOBAL_ALL);

    /* Install signal handlers for graceful shutdown */
    signal(SIGINT,  signal_handler);
    signal(SIGTERM, signal_handler);

    /* Parse peer URLs */
    int num_peers = 0;
    char **peer_urls = parse_peers(peers_str, &num_peers);

    if (num_peers > 0) {
        LOG_INFO("Configured %d peer(s):", num_peers);
        for (int i = 0; i < num_peers; i++) {
            LOG_INFO("  peer[%d] = %s", i, peer_urls[i]);
        }
    }

    /* Create core components */
    Blockchain *blockchain = blockchain_create(name);
    if (!blockchain) {
        fprintf(stderr, "Failed to create blockchain\n");
        for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
        free(peer_urls);
        curl_global_cleanup();
        return 1;
    }

    Operator *operator_ = operator_create(name, blockchain);
    if (!operator_) {
        fprintf(stderr, "Failed to create operator\n");
        blockchain_free(blockchain);
        for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
        free(peer_urls);
        curl_global_cleanup();
        return 1;
    }

    Miner *miner = miner_create(blockchain, log_level);
    if (!miner) {
        fprintf(stderr, "Failed to create miner\n");
        operator_free(operator_);
        blockchain_free(blockchain);
        for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
        free(peer_urls);
        curl_global_cleanup();
        return 1;
    }

    /* Apply GPU configuration */
    if (gpus_str) {
        if (strcmp(gpus_str, "none") == 0) {
            miner_set_gpus(miner, GPU_MODE_NONE, NULL, 0);
            LOG_INFO("GPU mining disabled (--gpus none)");
        } else if (strcmp(gpus_str, "all") == 0) {
            miner_set_gpus(miner, GPU_MODE_ALL, NULL, 0);
        } else {
            /* Parse comma-separated device indices */
            int ids[64];
            int count = 0;
            const char *p = gpus_str;
            while (*p && count < 64) {
                ids[count++] = atoi(p);
                while (*p && *p != ',') p++;
                if (*p == ',') p++;
            }
            if (count > 0) {
                miner_set_gpus(miner, GPU_MODE_SPECIFIC, ids, count);
                LOG_INFO("GPU mining on %d specific device(s)", count);
            }
        }
    }

    Node *node = node_create(host, port,
                             (const char **)peer_urls, num_peers,
                             blockchain);
    if (!node) {
        fprintf(stderr, "Failed to create node\n");
        miner_free(miner);
        operator_free(operator_);
        blockchain_free(blockchain);
        for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
        free(peer_urls);
        curl_global_cleanup();
        return 1;
    }

    Server *server = server_create(node, blockchain, operator_, miner);
    if (!server) {
        fprintf(stderr, "Failed to create server\n");
        node_free(node);
        miner_free(miner);
        operator_free(operator_);
        blockchain_free(blockchain);
        for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
        free(peer_urls);
        curl_global_cleanup();
        return 1;
    }

    /* Start the HTTP server */
    if (server_start(server, host, port) != 0) {
        fprintf(stderr, "Failed to start server on %s:%d\n", host, port);
        server_free(server);
        node_free(node);
        miner_free(miner);
        operator_free(operator_);
        blockchain_free(blockchain);
        for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
        free(peer_urls);
        curl_global_cleanup();
        return 1;
    }

    LOG_INFO("Listening http on port: %d", port);

    /* Main loop: sleep until a signal sets running = 0 */
    while (running) {
        sleep(1);
    }

    LOG_INFO("Shutting down...");

    /* Graceful cleanup in reverse construction order */
    server_stop(server);
    server_free(server);
    node_free(node);
    miner_free(miner);
    operator_free(operator_);
    blockchain_free(blockchain);

    for (int i = 0; i < num_peers; i++) free(peer_urls[i]);
    free(peer_urls);

    curl_global_cleanup();

    return 0;
}
