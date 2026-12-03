#ifndef STRATUM_LOCAL_PROTOCOL_H
#define STRATUM_LOCAL_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#define STRATUM_LOCAL_MAX_SCRIPTSIG_LEN          100 // BIP 34 standardness budget ceiling
#define STRATUM_LOCAL_MAX_SESSION_EXTRANONCE_LEN 8   // BIP Appendix B.1: 1..8 bytes
#define STRATUM_LOCAL_MAX_MINER_EXTRANONCE_LEN   16  // BIP Section 4.1 / Appendix B.1: 1..16 bytes
#define STRATUM_LOCAL_MAX_MERKLE_BRANCHES        16  // BIP Appendix B.1: 0..16 branches (0..512 bytes)
#define BIP141_WITNESS_SCALE_FACTOR              4   // BIP 141: 4 weight units per non-witness serialized byte

// Coinbase witness: marker + flag, one stack item, its CompactSize length, and
// the 32-byte witness reserved value.
#define STRATUM_LOCAL_COINBASE_WITNESS_WU (2 + 1 + 1 + 32)

// Exact BIP 141 weight of a coinbase with a 32-byte witness reserved value.
static inline uint32_t stratum_local_coinbase_weight(size_t legacy_cb_len)
{
    return (uint32_t)(legacy_cb_len * BIP141_WITNESS_SCALE_FACTOR + STRATUM_LOCAL_COINBASE_WITNESS_WU);
}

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
    STRATUM_LOCAL_SHARE_REJECTED        = 2
} stratum_local_share_status_t;

// Data structures
typedef struct {
    const char *user_identity;
    const char *user_agent;
    uint64_t nominal_hash_rate;                 // Declared physical device hashrate in H/s (0 for proxies)
} stratum_local_register_req_t;

typedef struct {
    stratum_local_reg_status_t status;
    char server_identity[65];                   // Logical server, pool, or proxy identifier (0..64 bytes + NUL)
    char server_agent[129];                     // Server software/version banner (0..128 bytes + NUL)
    uint8_t session_extranonce[STRATUM_LOCAL_MAX_SESSION_EXTRANONCE_LEN]; // Assigned extranonce prefix (1..8 bytes)
    size_t session_extranonce_len;
    char reject_reason[129];                    // Diagnostic explanation (0..128 bytes + NUL)
    uint32_t network_magic;
} stratum_local_register_resp_t;

typedef struct {
    uint32_t job_id;
    uint32_t version_rolling_mask;
    uint32_t coinbase_version;                  // consensus wire order (LE; e.g. 2)
    uint32_t coinbase_sequence;                 // consensus wire order (LE)
    uint32_t coinbase_locktime;                 // consensus wire order (LE)
    const uint8_t *scriptsig_head;              // view into payload
    size_t scriptsig_head_len;
    const uint8_t *template_graffiti;           // upstream/pool graffiti tag (e.g. "/Ocean/")
    size_t template_graffiti_len;
    const uint8_t *scriptsig_tail;              // optional trailing scriptSig bytes
    size_t scriptsig_tail_len;
    uint16_t template_vout_count;
    const uint8_t *template_vouts;              // view into contiguous serialized TxOuts in payload
    size_t template_vouts_len;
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
    uint8_t script_sig_len;                     // Max/exact scriptSig length (0 = dynamic open mode 2..100; >0 = exact closed mode)
} stratum_local_job_t;

typedef struct {
    uint8_t share_id;
    uint8_t target_id;                          // Echoes SetTarget.targetId this share was mined against (0 = initial default)
    uint32_t job_id;
    uint32_t nonce;
    uint32_t ntime;
    uint32_t version;
    const uint8_t *miner_extranonce;            // Session prefix + ASIC rolled counter (width chosen by miner firmware)
    size_t miner_extranonce_len;
    const uint8_t *miner_graffiti;              // Miner vanity text (empty if graffitiBudget == 0)
    size_t miner_graffiti_len;
    uint16_t miner_vout_count;
    const uint8_t *miner_vouts;                 // serialized TxOuts concatenated
    size_t miner_vouts_len;
    uint32_t coinbase_weight_need;              // Absolute BIP 141 weight of the full coinbase (must be > 0)
} stratum_local_submit_share_t;

typedef struct {
    uint8_t share_id;
    uint8_t target_id;                          // Echoes SetTarget.targetId this share was mined against (0 = initial default)
    uint32_t job_id;
    stratum_local_share_status_t status;
    char reason[129];
    bool block_found;
} stratum_local_share_resp_t;

typedef struct {
    uint8_t target[32]; // 32-byte LE target boundary
    uint8_t target_id;  // Session-scoped target identifier (0 = implicit default; emitted starts at 1)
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
 * @brief Encode a RegisterRequest into an unpacked single-segment Cap'n Proto frame.
 * Returns byte length written, or 0 on error.
 */
size_t stratum_local_encode_register_request(const stratum_local_register_req_t *req,
                                             uint8_t *out_buf, size_t out_cap);

/**
 * @brief Encode a SubmitShare into an unpacked single-segment Cap'n Proto frame.
 * Returns byte length written, or 0 on error.
 */
size_t stratum_local_encode_submit_share(const stratum_local_submit_share_t *share,
                                         uint8_t *out_buf, size_t out_cap);

#endif /* STRATUM_LOCAL_PROTOCOL_H */
