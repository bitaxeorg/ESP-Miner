#ifndef STRATUM_LOCAL_PROTOCOL_H
#define STRATUM_LOCAL_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_transport.h"
#include "capnp_wire.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STRATUM_LOCAL_DEFAULT_PORT     8336
#define STRATUM_LOCAL_DEFAULT_TLS_PORT 8337
#define STRATUM_LOCAL_MAX_FRAME_SIZE   CAPNP_MAX_FRAME_SIZE
#define STRATUM_LOCAL_MAX_MERKLE_PATH  16
#define STRATUM_LOCAL_MAX_OUTPUTS      16
#define STRATUM_LOCAL_MAX_BODY_LEN     100
#define STRATUM_LOCAL_DEFAULT_COINBASE_WEIGHT_BUDGET 4000
#define STRATUM_LOCAL_COINBASE_WITNESS_LEN 36 // BIP 141 SegWit witness overhead: marker(1) + flag(1) + stackCount(1) + compactSize(1) + witnessReserved(32)
#define STRATUM_LOCAL_EXTRANONCE2_LEN  sizeof(uint32_t) // Miner's 32-bit rolled counter in scriptSigTail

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
    uint32_t session_id;
    uint8_t scriptsig_body[STRATUM_LOCAL_MAX_BODY_LEN];
    size_t scriptsig_body_len;
    uint8_t initial_target[32]; // 32-byte LE target
    uint8_t max_scriptsig_len;
    char reject_reason[64];
    uint32_t network_magic;
} stratum_local_register_resp_t;

typedef struct {
    uint64_t job_id;
    uint32_t version_rolling_mask;
    const uint8_t *scriptsig_head;              // view into payload
    size_t scriptsig_head_len;
    uint32_t coinbase_sequence;                 // consensus wire order (LE)
    struct {
        const uint8_t *data;
        size_t len;
    } required_outputs[STRATUM_LOCAL_MAX_OUTPUTS];
    size_t required_outputs_count;
    size_t required_outputs_total_len;
    uint32_t coinbase_locktime;                 // consensus wire order (LE)
    const uint8_t *merkle_path[STRATUM_LOCAL_MAX_MERKLE_PATH]; // array of 32-byte branch views into payload
    size_t merkle_path_count;
    uint32_t version;
    const uint8_t *prev_hash;                   // 32-byte consensus wire order (LE) view into payload
    uint32_t ntime;                             // consensus wire order (LE)
    uint32_t nbits;
    uint32_t height;
    uint64_t total_reward_sats;
    uint64_t fees_sats;
    uint64_t unallocated_reward_sats;
    uint32_t tx_count;
    uint32_t coinbase_weight_budget;            // @16 :UInt32 (BIP 141 Weight Units remaining budget; default 4000 WU)
} stratum_local_job_t;

/**
 * @brief Calculate BIP 141 weight units added by miner additions (scriptSigTail + payoutOutputs).
 * AddedWeight(WU) = (len(scriptSigTail) + len(payoutOutputs)) * 4
 */
static inline size_t stratum_local_miner_added_weight(size_t scriptsig_tail_len, size_t payout_outputs_len)
{
    return (scriptsig_tail_len + payout_outputs_len) * 4;
}

/**
 * @brief Calculate BIP 141 weight units for a candidate coinbase transaction.
 * Weight(CoinbaseTx) = len(LegacyCoinbase) * 4 + 36 (SegWit witness overhead)
 */
static inline size_t stratum_local_coinbase_weight(size_t legacy_coinbase_len)
{
    return (legacy_coinbase_len * 4) + STRATUM_LOCAL_COINBASE_WITNESS_LEN;
}

typedef struct {
    uint32_t share_id;
    uint64_t job_id;
    uint32_t nonce;
    uint32_t ntime;
    uint32_t version;
    const uint8_t *scriptsig_tail;
    size_t scriptsig_tail_len;
    const uint8_t *payout_outputs;     // serialized TxOuts concatenated
    size_t payout_outputs_len;
    size_t payout_outputs_count;
} stratum_local_submit_share_t;

typedef struct {
    uint32_t share_id;
    uint64_t job_id;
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

#ifdef __cplusplus
}
#endif

#endif /* STRATUM_LOCAL_PROTOCOL_H */
