#ifndef ERRATA_MINER_H
#define ERRATA_MINER_H

#include "blockchain/blockchain.h"

/* GPU selection mode */
typedef enum {
    GPU_MODE_ALL,       /* use all available GPUs (default) */
    GPU_MODE_NONE,      /* CPU-only, no GPUs */
    GPU_MODE_SPECIFIC   /* use only the GPUs listed in gpu_ids */
} GpuMode;

typedef struct {
    Blockchain *blockchain;
    int log_level;
    char *fountain_secret;   /* ephemeral secret key hex (NULL if no fountain mined yet) */
    char *fountain_public;   /* ephemeral public key hex */
    GpuMode gpu_mode;
    int *gpu_ids;            /* array of CUDA device indices (GPU_MODE_SPECIFIC) */
    int num_gpu_ids;         /* length of gpu_ids array */
} Miner;

Miner *miner_create(Blockchain *bc, int log_level);
void miner_free(Miner *m);

/* Configure GPU usage. ids is copied internally.
 * miner_set_gpus(m, GPU_MODE_NONE, NULL, 0)   -- CPU only
 * miner_set_gpus(m, GPU_MODE_ALL, NULL, 0)     -- all GPUs
 * miner_set_gpus(m, GPU_MODE_SPECIFIC, ids, n) -- specific GPUs */
void miner_set_gpus(Miner *m, GpuMode mode, const int *ids, int count);

/* Mine a block. Returns mined Block (caller owns). reward/fee addresses are hex public keys. */
Block *miner_mine(Miner *m, const char *rewardAddress, const char *feeAddress);

/* Mine a fountain block (ephemeral keypair). Returns block, stores keypair in miner. */
Block *miner_fountain_mine(Miner *m);

/* Get current fountain keypair (may be NULL) */
const char *miner_get_fountain_secret(const Miner *m);
const char *miner_get_fountain_public(const Miner *m);

/* Generate next block candidate (before mining) */
Block *miner_generate_next_block(const char *rewardAddr, const char *feeAddr, Blockchain *bc);

/* Proof of work: find nonce. Multi-threaded with pthreads.
 * gpu_ids/num_gpu_ids select which CUDA devices to use (NULL/0 = none). */
Block *miner_prove_work(Block *block, int64_t difficulty,
                        const int *gpu_ids, int num_gpu_ids);

#endif
