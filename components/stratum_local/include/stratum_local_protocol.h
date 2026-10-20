#ifndef STRATUM_LOCAL_PROTOCOL_H
#define STRATUM_LOCAL_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
#include "miner_job.h"
#include "leb4.h"

#define STRATUM_LOCAL_MAX_SCRIPTSIG_LEN 100 // BIP 34 standardness budget ceiling
#define STRATUM_LOCAL_WORKER_NONCE_LEN sizeof(uint32_t) // Fixed 4-byte worker rolling slot
#define BIP141_WITNESS_SCALE_FACTOR    4 // BIP 141: 4 weight units per non-witness serialized byte

// Top-Level Discriminants (stratum.capnp union)
typedef enum {
    STRATUM_LOCAL_MSG_REGISTER_REQUEST  = 0,
    STRATUM_LOCAL_MSG_REGISTER_RESPONSE = 1,
    STRATUM_LOCAL_MSG_MINING_JOB        = 2,
    STRATUM_LOCAL_MSG_SUBMIT_SHARE      = 3,
    STRATUM_LOCAL_MSG_SHARE_RESPONSE    = 4,
    STRATUM_LOCAL_MSG_SET_TARGET        = 5,
    STRATUM_LOCAL_MSG_UNSUPPORTED       = 254, // Valid frame with unrecognized discriminant (future version)
    STRATUM_LOCAL_MSG_UNKNOWN           = 255  // Malformed framing or parse failure
} stratum_local_msg_type_t;

// RegisterStatus enum
typedef enum {
    STRATUM_LOCAL_REG_ACCEPTED          = 0,
    STRATUM_LOCAL_REG_UNAUTHORIZED      = 1,
    STRATUM_LOCAL_REG_REJECTED          = 2
} stratum_local_reg_status_t;

// ShareStatus enum
typedef enum {
    STRATUM_LOCAL_SHARE_ACCEPTED        = 0,
    STRATUM_LOCAL_SHARE_STALE           = 1,
    STRATUM_LOCAL_SHARE_DUPLICATE       = 2,
    STRATUM_LOCAL_SHARE_LOW_DIFF        = 3,
    STRATUM_LOCAL_SHARE_INVALID_COINBASE= 4,
    STRATUM_LOCAL_SHARE_INVALID_VERSION = 5,
    STRATUM_LOCAL_SHARE_INVALID_TIME    = 6,
    STRATUM_LOCAL_SHARE_OTHER_ERROR     = 7
} stratum_local_share_status_t;

// Data structures
typedef struct {
    const char *user_identity;
    const char *user_agent;
    uint64_t nominal_hash_rate;                 // Declared physical device hashrate in H/s (0 for proxies)
} stratum_local_register_req_t;

typedef struct {
    stratum_local_reg_status_t status;
    char server_agent[64];
    uint32_t worker_prefix;                     // Session-local LEB4 single-hop partition prefix (LE)
    uint8_t nonce_budget;                       // Derived rollable least-significant bits: 32 - leb4_bits(worker_prefix)
    char reject_reason[64];
    uint32_t network_magic;
} stratum_local_register_resp_t;

typedef struct {
    uint32_t job_id;
    uint32_t version_rolling_mask;
    uint32_t job_prefix;                        // Self-describing 1-based Nibble-LEB4 upstream path prefix (0 = root)
    uint32_t coinbase_version;                  // consensus wire order (LE; e.g. 2)
    const uint8_t *scriptsig_head;              // view into payload
    size_t scriptsig_head_len;
    uint32_t coinbase_sequence;                 // consensus wire order (LE)
    const uint8_t *template_vouts;              // view into contiguous serialized TxOuts in payload
    size_t template_vouts_len;
    uint16_t template_vout_count;
    uint32_t coinbase_locktime;                 // consensus wire order (LE)
    const uint8_t *scriptsig_tail;              // optional trailing scriptSig bytes
    size_t scriptsig_tail_len;
    const uint8_t *merkle_path;                 // view into contiguous (count * 32) bytes in payload
    size_t merkle_path_count;
    uint32_t version;
    const uint8_t *prev_hash;                   // 32-byte consensus wire order (LE) view into payload
    uint32_t ntime;                             // consensus wire order (LE)
    uint32_t nbits;
    uint32_t height;
    uint64_t total_sats;
    uint64_t unallocated_sats;
    uint16_t tx_count;
    uint32_t coinbase_weight_budget;            // BIP 141 Weight Units remaining budget
    uint8_t graffiti_budget;
} stratum_local_job_t;

typedef struct {
    uint8_t share_id;
    uint32_t job_id;
    uint32_t nonce;
    uint32_t ntime;
    uint32_t version;
    uint16_t miner_vout_count;
    uint32_t worker_nonce;                      // Fixed 4-byte LE worker rolling slot (workerPrefix | (counter & mask))
    const uint8_t *graffiti;                    // Miner vanity text (empty if graffitiBudget == 0)
    size_t graffiti_len;
    const uint8_t *miner_vouts;                 // serialized TxOuts concatenated
    size_t miner_vouts_len;
} stratum_local_submit_share_t;

typedef struct {
    uint8_t share_id;
    uint32_t job_id;
    stratum_local_share_status_t status;
    char reason[64];
    bool block_found;
} stratum_local_share_resp_t;

typedef struct {
    uint8_t target[32]; // 32-byte LE target boundary
} stratum_local_set_target_t;

/**
 * @brief Inspect the top-level message discriminant of an unpacked Cap'n Proto frame.
 */
stratum_local_msg_type_t stratum_local_get_msg_type(const uint8_t *payload, size_t payload_len);

/**
 * @brief Decode a RegisterResponse payload.
 */
esp_err_t stratum_local_decode_register_response(const uint8_t *payload, size_t payload_len,
                                                 stratum_local_register_resp_t *resp);

/**
 * @brief Decode a MiningJob payload.
 */
esp_err_t stratum_local_decode_job(const uint8_t *payload, size_t payload_len,
                                   stratum_local_job_t *job);

/**
 * @brief Decode a ShareResponse payload.
 */
esp_err_t stratum_local_decode_share_response(const uint8_t *payload, size_t payload_len,
                                              stratum_local_share_resp_t *resp);

/**
 * @brief Decode a SetTarget payload.
 */
esp_err_t stratum_local_decode_set_target(const uint8_t *payload, size_t payload_len,
                                          stratum_local_set_target_t *target);

/**
 * @brief Encode a RegisterRequest into an unpacked Cap'n Proto frame (without 4-byte BE length prefix).
 * Returns byte length written, or 0 on error.
 */
size_t stratum_local_encode_register_request(const stratum_local_register_req_t *req,
                                             uint8_t *out_buf, size_t out_cap);

/**
 * @brief Encode a SubmitShare into an unpacked Cap'n Proto frame (without 4-byte BE length prefix).
 * Returns byte length written, or 0 on error.
 */
size_t stratum_local_encode_submit_share(const stratum_local_submit_share_t *share,
                                         uint8_t *out_buf, size_t out_cap);

#endif /* STRATUM_LOCAL_PROTOCOL_H */
