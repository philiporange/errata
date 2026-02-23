#ifndef ERRATA_MINER_GPU_H
#define ERRATA_MINER_GPU_H

#ifdef ERRATA_CUDA_ENABLED

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* GPU mining: try nonces on a specific GPU, return found nonce or -1 */
int gpu_mine_batch(int device_id,
                   const char *prefix, int prefix_len,
                   int64_t start_nonce, int64_t nonce_count,
                   int64_t difficulty,
                   int64_t *out_nonce, char *out_hash);

/* Check if CUDA GPU is available */
int gpu_available(void);

/* Return number of CUDA devices */
int gpu_device_count(void);

#ifdef __cplusplus
}
#endif

#endif /* ERRATA_CUDA_ENABLED */
#endif
