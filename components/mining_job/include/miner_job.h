#ifndef MINER_JOB_H_
#define MINER_JOB_H_

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "asic_job.h"

typedef mining_job_source_t miner_job_type_t;

#define MAX_COINBASE_PREFIX_LEN 1024
#define MAX_COINBASE_SUFFIX_LEN 1000000
#define MAX_EXTRANONCE_2_LEN 32
#define MAX_MERKLE_BRANCHES 32
#define MAX_JOB_ID_LEN ASIC_JOB_ID_LEN
#define MINER_JOB_POOL_SIZE 8
#define MIN_POOL_DIFFICULTY 0.0001
#define MAX_POOL_DIFFICULTY 4294967295.0

typedef struct {
    miner_job_type_t type;
    char             job_id[MAX_JOB_ID_LEN];
    uint32_t         version;
    uint8_t          prev_hash[32]; // binary 32 bytes
    uint32_t         ntime;
    uint32_t         nbits;
    bool             clean_jobs;

    // Multi-pool difficulty and version rolling configuration
    uint8_t          pool_target[32];
    uint32_t         version_mask;

    // Extranonce configuration for this job / channel / pool
    uint8_t          extranonce1[32];
    uint8_t          extranonce1_len;
    uint8_t          extranonce2_len;
    uint8_t          pool_id;
    uint8_t          target_id;
    uint8_t          miner_graffiti_len;
    uint16_t         miner_graffiti_off;
    uint16_t         miner_vouts_off;
    uint16_t         miner_vouts_len;
    uint16_t         miner_vout_count;

    // Merkle tree branches (32-byte binary hashes)
    uint8_t          merkle_path[MAX_MERKLE_BRANCHES][32];
    uint8_t          merkle_path_count;

    // Coinbase binary payload (pointing to PSRAM-allocated buffers)
    uint8_t         *coinbase_prefix;
    uint16_t         coinbase_prefix_len;
    uint8_t         *coinbase_suffix;
    uint32_t         coinbase_suffix_len;

    // Pre-computed Merkle root (for SV2 Standard)
    uint8_t          merkle_root[32];

    // Stratum Local unallocated block reward in satoshis
    uint64_t         unallocated_reward_sats;

    // Timing diagnostics (microseconds)
    uint32_t         rx_time_us;
    uint32_t         parse_time_us;
} miner_job_t;

typedef struct {
    miner_job_t *slots;
} miner_job_pool_t;

// Per-instance ring buffer pool helpers
void miner_job_pool_init_instance(miner_job_pool_t *pool);
miner_job_t *miner_job_pool_get_slot(miner_job_pool_t *pool, size_t index);
void miner_job_pool_free(miner_job_pool_t *pool);

// Default ring buffer pool helpers
void miner_job_pool_init(void);
miner_job_t *miner_job_get_slot(size_t index);
// Suffix buffers must be heap-owned; resizing preserves the pointer on failure.
bool miner_job_resize_coinbase_suffix(miner_job_t *job, size_t length);

static inline bool miner_job_is_rollable(const miner_job_t *job)
{
    if (job == NULL || job->extranonce2_len == 0 || job->coinbase_prefix_len == 0) {
        return false;
    }
    return true;
}

#endif /* MINER_JOB_H_ */
