#include "miner/miner.h"
#include "config.h"
#include "crypto/crypto_util.h"
#include "crypto/crypto_eddsa.h"
#include "json/json_serialize.h"
#include "util/log.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>
#include <sys/time.h>

/* ---------------------------------------------------------------------------
 * Helpers
 * ------------------------------------------------------------------------- */

static double current_time(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec + tv.tv_usec / 1000000.0;
}

/* Check whether a transaction input references a UTXO that is already spent
 * in the selected candidate set or in the existing blockchain blocks.
 * Returns 1 if the input is double-spent, 0 otherwise. */
static int is_input_spent(const TxInput *input,
                          Transaction **selected, int selected_count,
                          Blockchain *bc) {
    /* Check against already-selected candidate transactions */
    for (int i = 0; i < selected_count; i++) {
        const Transaction *stx = selected[i];
        for (int j = 0; j < stx->data.num_inputs; j++) {
            const TxInput *si = &stx->data.inputs[j];
            if (si->index == input->index &&
                si->transaction && input->transaction &&
                strcmp(si->transaction, input->transaction) == 0) {
                return 1;
            }
        }
    }

    /* Check against confirmed transactions in blockchain blocks.
     * If the referenced UTXO has already been consumed by a confirmed
     * transaction input, it is a double-spend. */
    int block_count = 0;
    Block **blocks = blockchain_get_all_blocks(bc, &block_count);
    for (int b = 0; b < block_count; b++) {
        Block *blk = blocks[b];
        for (int t = 0; t < blk->num_transactions; t++) {
            Transaction *btx = blk->transactions[t];
            for (int k = 0; k < btx->data.num_inputs; k++) {
                const TxInput *bi = &btx->data.inputs[k];
                if (bi->index == input->index &&
                    bi->transaction && input->transaction &&
                    strcmp(bi->transaction, input->transaction) == 0) {
                    return 1;
                }
            }
        }
    }

    return 0;
}

/* Check whether a transaction has any negative output amounts.
 * Returns 1 if any output is negative, 0 otherwise. */
static int has_negative_outputs(const Transaction *tx) {
    for (int i = 0; i < tx->data.num_outputs; i++) {
        if (tx->data.outputs[i].amount < 0) {
            return 1;
        }
    }
    return 0;
}

/* Build a fee or reward transaction as a cJSON object, parse it via
 * transaction_from_json, and return the result. type is "fee" or "reward". */
static Transaction *make_system_transaction(const char *type,
                                            int64_t amount,
                                            const char *address) {
    /* Generate a random 64-char hex id */
    char tx_id[65];
    crypto_random_id(tx_id, 64);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "id", tx_id);
    cJSON_AddStringToObject(root, "type", type);

    cJSON *data = cJSON_CreateObject();
    cJSON_AddItemToObject(data, "inputs", cJSON_CreateArray());

    cJSON *outputs = cJSON_CreateArray();
    cJSON *out = cJSON_CreateObject();
    cJSON_AddNumberToObject(out, "amount", (double)amount);
    cJSON_AddStringToObject(out, "address", address);
    cJSON_AddItemToArray(outputs, out);
    cJSON_AddItemToObject(data, "outputs", outputs);

    cJSON_AddItemToObject(root, "data", data);

    Transaction *tx = transaction_from_json(root);
    cJSON_Delete(root);
    return tx;
}

/* ---------------------------------------------------------------------------
 * miner_generate_next_block
 *
 * Build the next candidate block from the pending transaction pool.
 * - Select up to TRANSACTIONS_PER_BLOCK valid pending transactions
 *   (pledge type with no negative outputs, no double-spends)
 * - Append a fee transaction if any user transactions were selected
 * - Append a reward transaction
 * - Return an unhashed block (nonce = 0, hash not yet meaningful)
 * ------------------------------------------------------------------------- */
Block *miner_generate_next_block(const char *rewardAddr,
                                 const char *feeAddr,
                                 Blockchain *bc) {
    if (!bc || !rewardAddr || !feeAddr) return NULL;

    /* Previous block info */
    Block *prev = blockchain_get_last_block(bc);
    if (!prev) return NULL;

    int new_index = prev->index + 1;
    const char *prev_hash = prev->hash;
    double timestamp = current_time();

    /* Select candidate transactions from pending pool */
    int pending_count = 0;
    Transaction **pending = blockchain_get_all_transactions(bc, &pending_count);

    /* Temporary array for selected transactions (pointers to clones) */
    Transaction **selected = NULL;
    int selected_count = 0;
    if (pending_count > 0) {
        selected = calloc(TRANSACTIONS_PER_BLOCK, sizeof(Transaction *));
    }

    for (int i = 0; i < pending_count && selected_count < TRANSACTIONS_PER_BLOCK; i++) {
        Transaction *ptx = pending[i];
        if (!ptx) continue;

        /* Only include pledge-type transactions (or reward type, though reward
         * should not normally be in the pending pool). Skip regular type and
         * any with negative outputs. */
        if (strcmp(ptx->type, "pledge") != 0 && strcmp(ptx->type, "reward") != 0) {
            continue;
        }

        /* Reject transactions with negative outputs */
        if (has_negative_outputs(ptx)) {
            LOG_WARN("Skipping tx %.16s...: negative output", ptx->id);
            continue;
        }

        /* Reject if any input is already spent */
        int double_spend = 0;
        for (int j = 0; j < ptx->data.num_inputs; j++) {
            if (is_input_spent(&ptx->data.inputs[j], selected, selected_count, bc)) {
                double_spend = 1;
                break;
            }
        }
        if (double_spend) {
            LOG_WARN("Skipping tx %.16s...: double-spend", ptx->id);
            continue;
        }

        selected[selected_count++] = transaction_clone(ptx);
    }

    /* Total transactions in block: selected + optional fee + reward */
    int total_txs = selected_count;
    if (selected_count > 0) total_txs++; /* fee tx */
    total_txs++; /* reward tx */

    Transaction **block_txs = calloc(total_txs, sizeof(Transaction *));
    int tx_idx = 0;

    /* Copy selected user transactions */
    for (int i = 0; i < selected_count; i++) {
        block_txs[tx_idx++] = selected[i];
    }

    /* Fee transaction (only if there were user transactions) */
    if (selected_count > 0) {
        int64_t fee_amount = FEE_PER_TRANSACTION * selected_count;
        Transaction *fee_tx = make_system_transaction("fee", fee_amount, feeAddr);
        block_txs[tx_idx++] = fee_tx;
    }

    /* Reward transaction */
    Transaction *reward_tx = make_system_transaction("reward", MINING_REWARD, rewardAddr);
    block_txs[tx_idx++] = reward_tx;

    /* Build the block */
    Block *block = calloc(1, sizeof(Block));
    if (!block) {
        for (int i = 0; i < tx_idx; i++) transaction_free(block_txs[i]);
        free(block_txs);
        free(selected);
        return NULL;
    }

    block->index = new_index;
    strncpy(block->previousHash, prev_hash, sizeof(block->previousHash) - 1);
    block->previousHash[sizeof(block->previousHash) - 1] = '\0';
    block->timestamp = timestamp;
    block->nonce = 0;
    block->transactions = block_txs;
    block->num_transactions = tx_idx;

    /* Compute initial hash */
    block_compute_hash(block);

    free(selected); /* selected pointers were moved into block_txs */

    LOG_INFO("Generated candidate block %d with %d transaction(s)", new_index, tx_idx);

    return block;
}

/* ---------------------------------------------------------------------------
 * Hash rate formatting helpers
 * ------------------------------------------------------------------------- */

static void format_hashrate(double rate, char *buf, size_t sz) {
    if (rate >= 1e12)      snprintf(buf, sz, "%.2f TH/s", rate / 1e12);
    else if (rate >= 1e9)  snprintf(buf, sz, "%.2f GH/s", rate / 1e9);
    else if (rate >= 1e6)  snprintf(buf, sz, "%.2f MH/s", rate / 1e6);
    else if (rate >= 1e3)  snprintf(buf, sz, "%.2f KH/s", rate / 1e3);
    else                   snprintf(buf, sz, "%.0f H/s",  rate);
}

static void format_hashes(int64_t count, char *buf, size_t sz) {
    double c = (double)count;
    if (c >= 1e12)      snprintf(buf, sz, "%.2fT hashes", c / 1e12);
    else if (c >= 1e9)  snprintf(buf, sz, "%.2fG hashes", c / 1e9);
    else if (c >= 1e6)  snprintf(buf, sz, "%.2fM hashes", c / 1e6);
    else if (c >= 1e3)  snprintf(buf, sz, "%.2fK hashes", c / 1e3);
    else                snprintf(buf, sz, "%" PRId64 " hashes", count);
}

/* ---------------------------------------------------------------------------
 * Multi-threaded CPU proof of work
 * ------------------------------------------------------------------------- */

typedef struct {
    Block *block;            /* cloned block for this thread */
    int64_t start_nonce;     /* starting nonce for this thread */
    int num_threads;         /* total number of threads */
    int64_t difficulty;      /* target difficulty threshold */
    atomic_int *found;       /* shared flag: set to 1 when a solution is found */
    _Atomic int64_t *total_hashes; /* shared hash counter */
    int winner;              /* 1 if this thread found the solution */
} MineThreadArg;

static void *mine_thread_func(void *arg) {
    MineThreadArg *mta = (MineThreadArg *)arg;
    Block *blk = mta->block;
    int64_t nonce = mta->start_nonce;
    int step = mta->num_threads;
    int64_t difficulty = mta->difficulty;
    atomic_int *found = mta->found;
    _Atomic int64_t *total_hashes = mta->total_hashes;

    mta->winner = 0;
    int64_t local_count = 0;

    while (!atomic_load(found)) {
        blk->nonce = nonce;
        blk->timestamp = current_time();
        block_compute_hash(blk);

        local_count++;
        if (local_count >= 1024) {
            atomic_fetch_add(total_hashes, local_count);
            local_count = 0;
        }

        if (block_get_difficulty(blk) < difficulty) {
            /* We found a valid nonce */
            if (!atomic_exchange(found, 1)) {
                /* First thread to set found wins */
                mta->winner = 1;
            }
            break;
        }

        nonce += step;
    }

    /* Flush remaining local count */
    if (local_count > 0) {
        atomic_fetch_add(total_hashes, local_count);
    }

    return NULL;
}

/* Build the hash prefix: index + previousHash + timestamp + JSON(transactions)
 * The nonce is NOT included — the GPU kernel appends it.
 * Returns a malloc'd string; caller must free. Sets *out_len to its length. */
static char *build_hash_prefix(Block *block, int *out_len) {
    StrBuilder sb;
    sb_init(&sb);

    char int_buf[32];
    snprintf(int_buf, sizeof(int_buf), "%d", block->index);
    sb_append(&sb, int_buf);

    sb_append(&sb, block->previousHash);

    char ts_buf[64];
    format_js_number(block->timestamp, ts_buf, sizeof(ts_buf));
    sb_append(&sb, ts_buf);

    char *txs_json = json_serialize_transactions(block->transactions,
                                                  block->num_transactions);
    if (txs_json) {
        sb_append(&sb, txs_json);
        free(txs_json);
    } else {
        sb_append(&sb, "[]");
    }

    *out_len = (int)sb_length(&sb);
    return sb_finish(&sb);
}

#ifdef ERRATA_CUDA_ENABLED
#include "miner/miner_gpu.h"

/* GPU mining thread: launches batches on the GPU while CPU threads also mine */
typedef struct {
    Block *block;           /* template block (for copying result back) */
    int64_t difficulty;
    atomic_int *found;
    _Atomic int64_t *total_hashes;
    int device_id;          /* CUDA device index */
    int num_gpus;           /* total number of GPUs (for nonce interleaving) */
    int winner;
    int64_t result_nonce;
    double result_timestamp;
    char result_hash[65];
} GpuMineArg;

static void *gpu_mine_thread_func(void *arg) {
    GpuMineArg *ga = (GpuMineArg *)arg;
    ga->winner = 0;

    /* Nonces per kernel launch — saturate the GPU */
    const int64_t BATCH_SIZE = 1 << 22;  /* ~4M nonces per launch */

    /* Each GPU starts at a different offset and strides by num_gpus batches */
    int64_t gpu_nonce = (int64_t)ga->device_id * BATCH_SIZE;
    int64_t nonce_stride = (int64_t)ga->num_gpus * BATCH_SIZE;

    while (!atomic_load(ga->found)) {
        /* Rebuild prefix with fresh timestamp each batch */
        Block *blk = ga->block;
        blk->timestamp = current_time();

        int prefix_len = 0;
        char *prefix = build_hash_prefix(blk, &prefix_len);

        int64_t out_nonce = 0;
        char out_hash[65] = {0};

        double batch_timestamp = blk->timestamp;

        int hit = gpu_mine_batch(ga->device_id,
                                  prefix, prefix_len,
                                  gpu_nonce, BATCH_SIZE,
                                  ga->difficulty,
                                  &out_nonce, out_hash);
        free(prefix);

        atomic_fetch_add(ga->total_hashes, BATCH_SIZE);

        if (hit) {
            if (!atomic_exchange(ga->found, 1)) {
                ga->winner = 1;
                ga->result_nonce = out_nonce;
                ga->result_timestamp = batch_timestamp;
                memcpy(ga->result_hash, out_hash, 65);
            }
            break;
        }

        gpu_nonce += nonce_stride;
    }

    return NULL;
}
#endif /* ERRATA_CUDA_ENABLED */

Block *miner_prove_work(Block *block, int64_t difficulty,
                        const int *gpu_ids, int num_gpu_ids) {
    if (!block) return NULL;

    /* Detect number of CPU cores */
    int num_cpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (num_cpu < 1) num_cpu = 1;
    if (num_cpu > 64) num_cpu = 64;

    int use_gpu = 0;
    int num_gpus = 0;
#ifdef ERRATA_CUDA_ENABLED
    if (gpu_ids && num_gpu_ids > 0) {
        use_gpu = 1;
        num_gpus = num_gpu_ids;
    }
#else
    (void)gpu_ids;
    (void)num_gpu_ids;
#endif

    if (num_gpus > 1) {
        LOG_INFO("Starting proof-of-work: %d CPU thread(s) + %d GPUs, difficulty %" PRId64,
                 num_cpu, num_gpus, difficulty);
    } else {
        LOG_INFO("Starting proof-of-work: %d CPU thread(s)%s, difficulty %" PRId64,
                 num_cpu, use_gpu ? " + GPU" : "", difficulty);
    }

    atomic_int found = 0;
    _Atomic int64_t total_hashes = 0;
    double t_start = current_time();

    /* --- CPU threads --- */
    pthread_t *cpu_threads = calloc(num_cpu, sizeof(pthread_t));
    MineThreadArg *cpu_args = calloc(num_cpu, sizeof(MineThreadArg));

    /* If GPU is active, offset CPU nonces to avoid overlap.
     * GPU searches nonces 0, 1, 2, ... sequentially in batches.
     * CPU threads search from a high offset with interleaved steps. */
    int64_t cpu_nonce_base = use_gpu ? (int64_t)2000000000 : 0;

    for (int i = 0; i < num_cpu; i++) {
        cpu_args[i].block = block_clone(block);
        cpu_args[i].start_nonce = cpu_nonce_base + i;
        cpu_args[i].num_threads = num_cpu;
        cpu_args[i].difficulty = difficulty;
        cpu_args[i].found = &found;
        cpu_args[i].total_hashes = &total_hashes;
        cpu_args[i].winner = 0;

        pthread_create(&cpu_threads[i], NULL, mine_thread_func, &cpu_args[i]);
    }

    /* --- GPU threads (one per device) --- */
#ifdef ERRATA_CUDA_ENABLED
    pthread_t *gpu_threads = NULL;
    GpuMineArg *gpu_args = NULL;
    if (use_gpu && num_gpus > 0) {
        gpu_threads = calloc(num_gpus, sizeof(pthread_t));
        gpu_args = calloc(num_gpus, sizeof(GpuMineArg));

        for (int i = 0; i < num_gpus; i++) {
            gpu_args[i].block = block_clone(block);
            gpu_args[i].difficulty = difficulty;
            gpu_args[i].found = &found;
            gpu_args[i].total_hashes = &total_hashes;
            gpu_args[i].device_id = gpu_ids[i];
            gpu_args[i].num_gpus = num_gpus;
            gpu_args[i].winner = 0;
            memset(gpu_args[i].result_hash, 0, 65);

            pthread_create(&gpu_threads[i], NULL, gpu_mine_thread_func, &gpu_args[i]);
        }
    }
#endif

    /* --- Wait for everyone --- */
    for (int i = 0; i < num_cpu; i++) {
        pthread_join(cpu_threads[i], NULL);
    }

#ifdef ERRATA_CUDA_ENABLED
    if (use_gpu && num_gpus > 0) {
        for (int i = 0; i < num_gpus; i++) {
            pthread_join(gpu_threads[i], NULL);
        }
    }
#endif

    /* --- Find the winner --- */
    Block *result = NULL;
    const char *winner_src = NULL;

    /* Check CPU threads */
    for (int i = 0; i < num_cpu; i++) {
        if (cpu_args[i].winner) {
            result = cpu_args[i].block;
            cpu_args[i].block = NULL;
            winner_src = "CPU";
        }
    }

#ifdef ERRATA_CUDA_ENABLED
    /* Check GPU threads */
    if (use_gpu && num_gpus > 0) {
        for (int i = 0; i < num_gpus; i++) {
            if (gpu_args[i].winner && !result) {
                /* Build the result block from the GPU's winning nonce/hash/timestamp.
                 * Recompute hash via OpenSSL to ensure correctness. */
                Block *gpu_block = gpu_args[i].block;
                gpu_block->nonce = gpu_args[i].result_nonce;
                gpu_block->timestamp = gpu_args[i].result_timestamp;
                block_compute_hash(gpu_block);

                if (block_get_difficulty(gpu_block) < difficulty) {
                    result = gpu_block;
                    gpu_args[i].block = NULL;
                    winner_src = "GPU";
                } else {
                    LOG_WARN("GPU%d found nonce %" PRId64 " but recomputed hash doesn't meet difficulty"
                             " (gpu_hash=%.16s... cpu_hash=%.16s...)",
                             i, gpu_args[i].result_nonce, gpu_args[i].result_hash, gpu_block->hash);
                }
            }
        }
        /* Free non-winning GPU clones */
        for (int i = 0; i < num_gpus; i++) {
            if (gpu_args[i].block) {
                block_free(gpu_args[i].block);
            }
        }
        free(gpu_threads);
        free(gpu_args);
    }
#endif

    /* Free non-winning CPU clones */
    for (int i = 0; i < num_cpu; i++) {
        if (cpu_args[i].block) {
            block_free(cpu_args[i].block);
        }
    }

    free(cpu_threads);
    free(cpu_args);

    if (result) {
        double t_end = current_time();
        double elapsed = t_end - t_start;
        int64_t hashes = atomic_load(&total_hashes);
        double rate = elapsed > 0 ? hashes / elapsed : 0;

        char rate_buf[64], hash_buf[64];
        format_hashrate(rate, rate_buf, sizeof(rate_buf));
        format_hashes(hashes, hash_buf, sizeof(hash_buf));

        LOG_INFO("Block mined by %s! nonce=%" PRId64 " hash=%.16s... [%.1fs, %s, %s]",
                 winner_src ? winner_src : "?", result->nonce, result->hash,
                 elapsed, hash_buf, rate_buf);
    }

    return result;
}

/* ---------------------------------------------------------------------------
 * Miner lifecycle
 * ------------------------------------------------------------------------- */

Miner *miner_create(Blockchain *bc, int log_level) {
    Miner *m = calloc(1, sizeof(Miner));
    if (!m) return NULL;

    m->blockchain = bc;
    m->log_level = log_level;
    m->fountain_secret = NULL;
    m->fountain_public = NULL;
    m->gpu_mode = GPU_MODE_ALL;
    m->gpu_ids = NULL;
    m->num_gpu_ids = 0;

    return m;
}

void miner_free(Miner *m) {
    if (!m) return;
    free(m->fountain_secret);
    free(m->fountain_public);
    free(m->gpu_ids);
    free(m);
}

void miner_set_gpus(Miner *m, GpuMode mode, const int *ids, int count) {
    if (!m) return;
    free(m->gpu_ids);
    m->gpu_mode = mode;
    m->gpu_ids = NULL;
    m->num_gpu_ids = 0;
    if (mode == GPU_MODE_SPECIFIC && ids && count > 0) {
        m->gpu_ids = malloc(count * sizeof(int));
        if (m->gpu_ids) {
            memcpy(m->gpu_ids, ids, count * sizeof(int));
            m->num_gpu_ids = count;
        }
    }
}

/* ---------------------------------------------------------------------------
 * miner_mine
 *
 * Generate a candidate block and run proof-of-work to find a valid nonce.
 * Returns the mined block (caller owns it and is responsible for adding
 * it to the blockchain).
 * ------------------------------------------------------------------------- */
Block *miner_mine(Miner *m, const char *rewardAddress, const char *feeAddress) {
    if (!m || !rewardAddress || !feeAddress) return NULL;

    Block *candidate = miner_generate_next_block(rewardAddress, feeAddress, m->blockchain);
    if (!candidate) {
        LOG_ERROR("Failed to generate candidate block");
        return NULL;
    }

    int64_t difficulty = blockchain_get_difficulty(m->blockchain, candidate->index);
    LOG_INFO("Mining block %d at difficulty %" PRId64, candidate->index, difficulty);

    /* Resolve GPU device list based on mode */
    int *gpu_ids = NULL;
    int num_gpu_ids = 0;

    if (m->gpu_mode == GPU_MODE_NONE) {
        /* no GPUs */
    } else if (m->gpu_mode == GPU_MODE_SPECIFIC) {
        gpu_ids = m->gpu_ids;
        num_gpu_ids = m->num_gpu_ids;
    } else {
        /* GPU_MODE_ALL: build list of all available devices */
#ifdef ERRATA_CUDA_ENABLED
        if (gpu_available()) {
            int total = gpu_device_count();
            if (total > 0) {
                gpu_ids = alloca(total * sizeof(int));
                for (int i = 0; i < total; i++) gpu_ids[i] = i;
                num_gpu_ids = total;
            }
        }
#endif
    }

    Block *mined = miner_prove_work(candidate, difficulty, gpu_ids, num_gpu_ids);
    block_free(candidate);

    return mined;
}

/* ---------------------------------------------------------------------------
 * miner_fountain_mine
 *
 * Generate a random ephemeral keypair, mine a block where both the reward
 * and fee addresses are the ephemeral public key, and store the keypair
 * in the miner for later retrieval.
 * ------------------------------------------------------------------------- */
Block *miner_fountain_mine(Miner *m) {
    if (!m) return NULL;

    /* Generate a random 64-char hex secret */
    char secret_hex[65];
    crypto_random_id(secret_hex, 64);

    /* Derive Ed25519 public key from the secret */
    char public_hex[65];
    eddsa_generate_keypair(secret_hex, public_hex);

    LOG_INFO("Fountain mining with ephemeral key %.16s...", public_hex);

    /* Mine with the ephemeral public key as both reward and fee address */
    Block *mined = miner_mine(m, public_hex, public_hex);

    if (mined) {
        /* Store the ephemeral keypair, replacing any previous one */
        free(m->fountain_secret);
        free(m->fountain_public);
        m->fountain_secret = strdup(secret_hex);
        m->fountain_public = strdup(public_hex);
    }

    return mined;
}

/* ---------------------------------------------------------------------------
 * Fountain keypair accessors
 * ------------------------------------------------------------------------- */

const char *miner_get_fountain_secret(const Miner *m) {
    return m ? m->fountain_secret : NULL;
}

const char *miner_get_fountain_public(const Miner *m) {
    return m ? m->fountain_public : NULL;
}
