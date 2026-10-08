#include "stratum_local_protocol.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "stratum_local_proto";

static void log_decode_failure(const char *msg_name, const uint8_t *payload, size_t payload_len)
{
    if (!payload || payload_len == 0) return;
    char hex[33] = {0};
    size_t dump_len = (payload_len < 16) ? payload_len : 16;
    for (size_t i = 0; i < dump_len; i++) {
        snprintf(&hex[i * 2], 3, "%02x", payload[i]);
    }
    ESP_LOGW(TAG, "Decode failure for %s (len=%zu, first_%zubytes=%s)",
             msg_name, payload_len, dump_len, hex);
}

stratum_local_msg_type_t stratum_local_get_msg_type(const uint8_t *payload, size_t payload_len)
{
    if (!payload || payload_len < 24 || ((uintptr_t)payload & 0x7) != 0) {
        return STRATUM_LOCAL_MSG_UNKNOWN;
    }

    size_t seg_words = 0;
    if (capnp_parse_single_segment_header(payload, payload_len, &seg_words) != ESP_OK) {
        return STRATUM_LOCAL_MSG_UNKNOWN;
    }

    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    // Word 1: Root Struct Pointer (points to StratumMessage struct: data >= 1)
    size_t root_data_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 1, 1, &root_data_idx)) {
        return STRATUM_LOCAL_MSG_UNKNOWN;
    }

    // StratumMessage union discriminant is stored as a 16-bit integer at byte offset 0 of its data section
    const uint8_t *root_data = (const uint8_t *)&words[root_data_idx];
    uint16_t disc = capnp_read_u16_le(root_data);
    if (disc <= 5) {
        return (stratum_local_msg_type_t)disc;
    }
    return STRATUM_LOCAL_MSG_UNSUPPORTED;
}

esp_err_t stratum_local_decode_register_response(const uint8_t *payload, size_t payload_len,
                                                 stratum_local_register_resp_t *resp)
{
    if (!payload || !resp || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_REGISTER_RESPONSE) {
        log_decode_failure("RegisterResponse", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(resp, 0, sizeof(*resp));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    // Word 3: pointer to RegisterResponse struct (2 data words + 4 pointer words = 6 words)
    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 6, &struct_idx)) {
        log_decode_failure("RegisterResponse (struct_idx)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    uint16_t data_words = capnp_struct_data_words(words[3]);
    if (data_words < 2) {
        log_decode_failure("RegisterResponse (data_words < 2)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // RegisterResponse data section:
    // Word 0:
    // bytes 0..1: status (UInt16 enum)
    // byte 2: maxScriptSigLen (UInt8, verbatim, no schema default)
    // byte 3: padding (0)
    // bytes 4..7: networkMagic (UInt32)
    // Word 1:
    // bytes 8..11: sessionId (UInt32)
    // bytes 12..15: padding (0)
    const uint8_t *data = (const uint8_t *)&words[struct_idx];
    resp->status = (stratum_local_reg_status_t)capnp_read_u16_le(data);
    uint8_t mss = data[2];
    resp->max_scriptsig_len = (mss > 0) ? mss : 100;
    resp->network_magic = capnp_read_u32_le(data + 4);
    resp->session_id = capnp_read_u32_le(data + 8);

    // RegisterResponse pointer section (starts at struct_idx + data_words)
    size_t ptr_base = struct_idx + data_words;
    uint16_t ptr_words = capnp_struct_ptr_words(words[3]);
    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;

    // ptr 0: serverAgent (Text)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 0, &ptr_data, &ptr_len) && ptr_data && ptr_len > 0) {
        if (ptr_data[ptr_len - 1] == '\0') {
            ptr_len--;
        }
        size_t cpy = (ptr_len < sizeof(resp->server_agent) - 1) ? ptr_len : sizeof(resp->server_agent) - 1;
        memcpy(resp->server_agent, ptr_data, cpy);
        resp->server_agent[cpy] = '\0';
    }

    // ptr 1: initialTarget (Data, 32 bytes)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 1, &ptr_data, &ptr_len)) {
        if (ptr_len == 32 && ptr_data) {
            memcpy(resp->initial_target, ptr_data, 32);
        }
    }

    // ptr 2: scriptSigBody (Data)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 2, &ptr_data, &ptr_len) && ptr_data && ptr_len > 0) {
        size_t cpy = (ptr_len < sizeof(resp->scriptsig_body)) ? ptr_len : sizeof(resp->scriptsig_body);
        memcpy(resp->scriptsig_body, ptr_data, cpy);
        resp->scriptsig_body_len = cpy;
    }

    // ptr 3: rejectReason (Text, optional)
    if (ptr_words >= 4 && capnp_resolve_data_ptr(words, total_words, ptr_base + 3, &ptr_data, &ptr_len) && ptr_data && ptr_len > 0) {
        if (ptr_data[ptr_len - 1] == '\0') {
            ptr_len--;
        }
        size_t cpy = (ptr_len < sizeof(resp->reject_reason) - 1) ? ptr_len : sizeof(resp->reject_reason) - 1;
        memcpy(resp->reject_reason, ptr_data, cpy);
        resp->reject_reason[cpy] = '\0';
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_job(const uint8_t *payload, size_t payload_len,
                                   stratum_local_job_t *job)
{
    if (!payload || !job || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_MINING_JOB) {
        log_decode_failure("MiningJob", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(job, 0, sizeof(*job));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    // Word 3: pointer to MiningJob struct (9 data words + 4 pointer words = 13 words)
    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 13, &struct_idx)) {
        log_decode_failure("MiningJob (struct_idx)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    uint16_t data_words = capnp_struct_data_words(words[3]);
    if (data_words < 9) {
        log_decode_failure("MiningJob (data_words < 9)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // Data section (9 words = 72 bytes)
    const uint8_t *d = (const uint8_t *)&words[struct_idx];
    job->job_id = capnp_read_u64_le(d);                         // Word 0 (bytes 0..7)
    job->version_rolling_mask = capnp_read_u32_le(d + 8);      // Word 1 (bytes 8..11)
    job->coinbase_sequence = capnp_read_u32_le(d + 12);         // Word 1 (bytes 12..15)
    job->coinbase_locktime = capnp_read_u32_le(d + 16);         // Word 2 (bytes 16..19)
    job->version = capnp_read_u32_le(d + 20);                   // Word 2 (bytes 20..23)
    job->ntime = capnp_read_u32_le(d + 24);                     // Word 3 (bytes 24..27)
    job->nbits = capnp_read_u32_le(d + 28);                     // Word 3 (bytes 28..31)
    job->height = capnp_read_u32_le(d + 32);                    // Word 4 (bytes 32..35)
    job->tx_count = capnp_read_u32_le(d + 36);                  // Word 4 (bytes 36..39)
    job->total_reward_sats = capnp_read_u64_le(d + 40);         // Word 5 (bytes 40..47)
    job->fees_sats = capnp_read_u64_le(d + 48);                 // Word 6 (bytes 48..55)
    job->unallocated_reward_sats = capnp_read_u64_le(d + 56);   // Word 7 (bytes 56..63)
    uint32_t cwb = capnp_read_u32_le(d + 64);                   // Word 8 (bytes 64..67)
    job->coinbase_weight_budget = (cwb > 0) ? cwb : STRATUM_LOCAL_DEFAULT_COINBASE_WEIGHT_BUDGET;

    // Pointer section (4 pointers at struct_idx + data_words .. struct_idx + data_words + 3)
    size_t ptr_base = struct_idx + data_words;
    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;

    // ptr 0: scriptSigHead (Data)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 0, &ptr_data, &ptr_len)) {
        job->scriptsig_head = ptr_data;
        job->scriptsig_head_len = ptr_len;
    }

    // ptr 1: requiredOutputs (List of Data)
    size_t req_first_ptr = 0;
    uint32_t out_count = 0;
    if (capnp_resolve_data_list_ptr(words, total_words, ptr_base + 1, &req_first_ptr, &out_count)) {
        if (out_count > STRATUM_LOCAL_MAX_OUTPUTS) {
            log_decode_failure("MiningJob (requiredOutputs count exceeded)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }

        size_t total_out_len = 0;
        for (uint32_t i = 0; i < out_count; ++i) {
            size_t out_ptr_idx = req_first_ptr + i;
            const uint8_t *o_data = NULL;
            size_t o_len = 0;
            if (!capnp_resolve_data_ptr(words, total_words, out_ptr_idx, &o_data, &o_len) || !o_data) {
                log_decode_failure("MiningJob (requiredOutputs element invalid)", payload, payload_len);
                return ESP_ERR_INVALID_SIZE;
            }
            job->required_outputs[i].data = o_data;
            job->required_outputs[i].len = o_len;
            total_out_len += o_len;
        }
        job->required_outputs_count = out_count;
        job->required_outputs_total_len = total_out_len;
    }

    // ptr 2: merklePath (List of Data)
    size_t mp_first_ptr = 0;
    uint32_t branch_count = 0;
    if (capnp_resolve_data_list_ptr(words, total_words, ptr_base + 2, &mp_first_ptr, &branch_count)) {
        if (branch_count > STRATUM_LOCAL_MAX_MERKLE_PATH) {
            log_decode_failure("MiningJob (merklePath count exceeded)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }

        for (uint32_t i = 0; i < branch_count; ++i) {
            size_t branch_ptr_idx = mp_first_ptr + i;
            const uint8_t *b_data = NULL;
            size_t b_len = 0;
            // BIP requirement: every intermediate branch hash MUST be exactly 32 bytes!
            if (!capnp_resolve_data_ptr(words, total_words, branch_ptr_idx, &b_data, &b_len) || b_len != 32 || !b_data) {
                log_decode_failure("MiningJob (merkle branch != 32)", payload, payload_len);
                return ESP_ERR_INVALID_SIZE;
            }
            job->merkle_path[i] = b_data;
        }
        job->merkle_path_count = branch_count;
    }

    // ptr 3: prevHash (Data, MUST be exactly 32 bytes)
    if (!capnp_resolve_data_ptr(words, total_words, ptr_base + 3, &ptr_data, &ptr_len) || ptr_len != 32 || !ptr_data) {
        log_decode_failure("MiningJob (prevHash != 32)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }
    job->prev_hash = ptr_data;

    return ESP_OK;
}

esp_err_t stratum_local_decode_share_response(const uint8_t *payload, size_t payload_len,
                                              stratum_local_share_resp_t *resp)
{
    if (!payload || !resp || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_SHARE_RESPONSE) {
        log_decode_failure("ShareResponse", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(resp, 0, sizeof(*resp));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 3, &struct_idx)) {
        log_decode_failure("ShareResponse (struct_idx)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE; // 2 data words + 1 pointer word
    }

    const uint8_t *d = (const uint8_t *)&words[struct_idx];
    resp->share_id = capnp_read_u32_le(d);
    resp->status = (stratum_local_share_status_t)capnp_read_u16_le(d + 4);
    resp->block_found = (d[6] != 0);
    resp->job_id = capnp_read_u64_le(d + 8);

    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;
    if (capnp_resolve_data_ptr(words, total_words, struct_idx + 2, &ptr_data, &ptr_len) && ptr_data && ptr_len > 0) {
        if (ptr_data[ptr_len - 1] == '\0') {
            ptr_len--;
        }
        size_t cpy = (ptr_len < sizeof(resp->reason) - 1) ? ptr_len : sizeof(resp->reason) - 1;
        memcpy(resp->reason, ptr_data, cpy);
        resp->reason[cpy] = '\0';
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_set_target(const uint8_t *payload, size_t payload_len,
                                          stratum_local_set_target_t *target)
{
    if (!payload || !target || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_SET_TARGET) {
        log_decode_failure("SetTarget", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(target, 0, sizeof(*target));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 1, &struct_idx)) {
        log_decode_failure("SetTarget (struct_idx)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // SetTarget: 0 data words, 1 pointer word at struct_idx
    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;
    if (capnp_resolve_data_ptr(words, total_words, struct_idx, &ptr_data, &ptr_len) && ptr_len >= 32 && ptr_data) {
        memcpy(target->target, ptr_data, 32);
        return ESP_OK;
    }

    log_decode_failure("SetTarget (target len != 32)", payload, payload_len);
    return ESP_FAIL;
}

size_t stratum_local_encode_register_request(const stratum_local_register_req_t *req,
                                             uint8_t *out_buf, size_t out_cap)
{
    if (!req || !out_buf || out_cap < 80 || ((uintptr_t)out_buf & 0x7) != 0) return 0;

    const char *user = req->user_identity ? req->user_identity : "worker";
    const char *agent = req->user_agent ? req->user_agent : "ESP-Miner/2.0";

    size_t user_len = strlen(user) + 1;     // include null byte for Cap'n Proto Text
    size_t agent_len = strlen(agent) + 1;

    size_t user_words = (user_len + 7) / 8;
    size_t agent_words = (agent_len + 7) / 8;

    size_t total_words = 7 + user_words + agent_words;
    size_t total_bytes = total_words * 8;
    if (out_cap < total_bytes) return 0;

    memset(out_buf, 0, total_bytes);
    uint64_t *words = (uint64_t *)out_buf;

    // Word 1: Root Struct Pointer (StratumMessage: data=1, ptr=1, offset=0)
    words[1] = capnp_make_struct_ptr(0, 1, 1);

    // Word 2: StratumMessage Data Section: discriminant = 0 (RegisterRequest)
    words[2] = 0;

    // Word 3: StratumMessage Pointer Section: points to RegisterRequest (data=1, ptr=2, offset=0)
    words[3] = capnp_make_struct_ptr(0, 1, 2);

    // Word 4: RegisterRequest Data Section: nominalHashRate (UInt64, 8 bytes)
    words[4] = req->nominal_hash_rate;

    // Word 5: userIdentity Text Pointer -> points to Word 7
    // offset = 7 - (5 + 1) = 1
    words[5] = capnp_make_list_ptr(1, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)user_len);

    // Word 6: userAgent Text Pointer -> points to Word 7 + user_words
    // offset = (7 + user_words) - (6 + 1) = user_words
    words[6] = capnp_make_list_ptr((int32_t)user_words, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)agent_len);

    // Word 7+: Copy string data
    memcpy(&words[7], user, strlen(user));
    memcpy(&words[7 + user_words], agent, strlen(agent));

    // Word 0: Stream Header [0, seg0_words] (written last using actual word count)
    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));

    return total_bytes;
}

size_t stratum_local_encode_submit_share(const stratum_local_submit_share_t *share,
                                         uint8_t *out_buf, size_t out_cap)
{
    if (!share || !out_buf || out_cap < 80 || ((uintptr_t)out_buf & 0x7) != 0) return 0;

    size_t tail_len = share->scriptsig_tail_len;
    size_t tail_words = (tail_len + 7) / 8;

    size_t payout_len = share->payout_outputs_len;
    size_t payout_words = (payout_len + 7) / 8;
    bool has_payout = (share->payout_outputs_count > 0 && payout_len > 0 && share->payout_outputs != NULL);

    // Total words:
    // Header (1) + Root ptr (1) + Union disc (1) + SubmitShare ptr (1) +
    // SubmitShare data (3) + SubmitShare ptrs (2) = 9 words.
    // + tail_words
    // + (has_payout ? (1 + payout_words) : 0)  // 1 pointer for List(Data) + serialized TxOut words
    size_t total_words = 9 + tail_words + (has_payout ? (1 + payout_words) : 0);
    size_t total_bytes = total_words * 8;
    if (out_cap < total_bytes) return 0;

    memset(out_buf, 0, total_bytes);
    uint64_t *words = (uint64_t *)out_buf;

    // Word 1: Root Struct Pointer (StratumMessage: data=1, ptr=1, offset=0)
    words[1] = capnp_make_struct_ptr(0, 1, 1);

    // Word 2: StratumMessage Data Section: discriminant = 3 (SubmitShare)
    words[2] = 3;

    // Word 3: Pointer to SubmitShare (data=3, ptr=2, offset=0)
    words[3] = capnp_make_struct_ptr(0, 3, 2);

    // Word 4: shareId (uint32, bytes 0..3) + nonce (uint32, bytes 4..7)
    words[4] = (uint64_t)share->share_id | ((uint64_t)share->nonce << 32);

    // Word 5: jobId (uint64, bytes 8..15)
    words[5] = share->job_id;

    // Word 6: ntime (uint32, bytes 16..19) + version (uint32, bytes 20..23)
    words[6] = (uint64_t)share->ntime | ((uint64_t)share->version << 32);

    // Word 7: scriptSigTail Data Pointer
    if (tail_len > 0) {
        // Points to Word 9 (offset = 9 - (7 + 1) = 1)
        words[7] = capnp_make_list_ptr(1, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)tail_len);
    } else {
        // Minimal delegated submit: empty scriptSigTail represented as null pointer
        words[7] = 0;
    }

    // Word 8: payoutOutputs List(Data) Pointer
    if (has_payout) {
        // Pointer list starts at Word (9 + tail_words)
        // offset = (9 + tail_words) - (8 + 1) = tail_words
        words[8] = capnp_make_list_ptr((int32_t)tail_words, CAPNP_ELEM_SIZE_POINTER, (uint32_t)share->payout_outputs_count);
    } else {
        // Minimal delegated submit: empty payoutOutputs represented as null pointer
        words[8] = 0;
    }

    // Word 9+: Copy scriptSigTail bytes
    if (tail_len > 0 && share->scriptsig_tail) {
        memcpy(&words[9], share->scriptsig_tail, tail_len);
    }

    // Payout outputs list and payload
    if (has_payout) {
        size_t payout_list_idx = 9 + tail_words;
        // Pointer 0 in payoutOutputs list points to the data immediately following (offset = 0)
        words[payout_list_idx] = capnp_make_list_ptr(0, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)payout_len);
        memcpy(&words[payout_list_idx + 1], share->payout_outputs, payout_len);
    }

    // Word 0: Stream Header (written last with exact total_words)
    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));

    return total_bytes;
}

