#include "stratum_local_protocol.h"
#include "capnp_wire.h"
#include "miner_job.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "stratum_local_proto";

static uint8_t expected_merkle_depth(uint16_t tx_count)
{
    uint8_t depth = 0;
    uint32_t n = tx_count;
    while (n > 1) {
        n = (n + 1) / 2;
        depth++;
    }
    return depth;
}

static bool read_compact_size(const uint8_t *buf, size_t len, size_t *offset, uint64_t *out_val)
{
    if (*offset >= len) {
        return false;
    }
    uint8_t first = buf[(*offset)++];
    if (first < 0xFD) {
        *out_val = first;
        return true;
    }
    if (first == 0xFD) {
        if (len - *offset < 2) return false;
        *out_val = capnp_read_u16_le(buf + *offset);
        *offset += 2;
        return (*out_val >= 0xFD);
    }
    if (first == 0xFE) {
        if (len - *offset < 4) return false;
        *out_val = capnp_read_u32_le(buf + *offset);
        *offset += 4;
        return (*out_val > 0xFFFF);
    }
    if (len - *offset < 8) return false;
    *out_val = capnp_read_u64_le(buf + *offset);
    *offset += 8;
    return (*out_val > 0xFFFFFFFFULL);
}

static bool validate_template_vouts(const uint8_t *vouts, size_t vouts_len,
                                    uint16_t vout_count, uint64_t *out_sum_sats)
{
    if (!vouts || vouts_len == 0 || vout_count == 0 || !out_sum_sats) {
        return false;
    }

    size_t offset = 0;
    uint64_t total = 0;
    for (uint16_t i = 0; i < vout_count; i++) {
        if (vouts_len - offset < 8) {
            return false;
        }
        uint64_t value = capnp_read_u64_le(vouts + offset);
        offset += 8;
        if (value > UINT64_MAX - total) {
            return false;
        }
        total += value;

        uint64_t script_len = 0;
        if (!read_compact_size(vouts, vouts_len, &offset, &script_len)) {
            return false;
        }
        if (script_len > vouts_len - offset) {
            return false;
        }
        offset += (size_t)script_len;
    }

    if (offset != vouts_len) {
        return false;
    }
    *out_sum_sats = total;
    return true;
}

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
    if (!capnp_resolve_struct(words, total_words, 1, 1, 0, &root_data_idx, NULL, NULL)) {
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

static bool resolve_envelope_payload_ptr(const uint8_t *payload, size_t payload_len,
                                         stratum_local_msg_type_t expected_type,
                                         size_t *out_total_words, size_t *out_payload_ptr_idx)
{
    if (!payload || !out_total_words || !out_payload_ptr_idx ||
        payload_len < 24 || ((uintptr_t)payload & 0x7) != 0) {
        return false;
    }

    size_t seg_words = 0;
    if (capnp_parse_single_segment_header(payload, payload_len, &seg_words) != ESP_OK) {
        return false;
    }

    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = seg_words + 1;
    size_t root_data_idx = 0;
    size_t root_ptr_base = 0;
    if (!capnp_resolve_struct(words, total_words, 1, 1, 1, &root_data_idx, &root_ptr_base, NULL)) {
        return false;
    }

    uint16_t disc = capnp_read_u16_le((const uint8_t *)&words[root_data_idx]);
    if (disc != (uint16_t)expected_type) {
        return false;
    }

    *out_total_words = total_words;
    *out_payload_ptr_idx = root_ptr_base;
    return true;
}

esp_err_t stratum_local_decode_register_response(const uint8_t *payload, size_t payload_len,
                                                 stratum_local_register_resp_t *resp)
{
    if (!payload || !resp || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t total_words = 0;
    size_t payload_ptr_idx = 0;
    if (!resolve_envelope_payload_ptr(payload, payload_len, STRATUM_LOCAL_MSG_REGISTER_RESPONSE,
                                      &total_words, &payload_ptr_idx)) {
        log_decode_failure("RegisterResponse", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(resp, 0, sizeof(*resp));
    const uint64_t *words = (const uint64_t *)payload;

    // Pointer to RegisterResponse struct (data >= 1, ptr >= 1)
    size_t struct_idx = 0;
    size_t ptr_base = 0;
    uint16_t ptr_words = 0;
    if (!capnp_resolve_struct(words, total_words, payload_ptr_idx, 1, 1, &struct_idx, &ptr_base, &ptr_words)) {
        log_decode_failure("RegisterResponse (struct)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // RegisterResponse data section (1 word = 8 bytes):
    // bytes 0..1: status (UInt16 enum), bytes 4..7: networkMagic (UInt32)
    const uint8_t *data = (const uint8_t *)&words[struct_idx];
    resp->status = (stratum_local_reg_status_t)capnp_read_u16_le(data);
    resp->network_magic = capnp_read_u32_le(data + 4);

    if (ptr_words >= 4) {
        // ptr 0: serverIdentity (Text)
        if (!capnp_resolve_text(words, total_words, ptr_base + 0, resp->server_identity, sizeof(resp->server_identity))) {
            log_decode_failure("RegisterResponse (serverIdentity)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }

        // ptr 1: serverAgent (Text)
        if (!capnp_resolve_text(words, total_words, ptr_base + 1, resp->server_agent, sizeof(resp->server_agent))) {
            log_decode_failure("RegisterResponse (serverAgent)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }

        // ptr 2: sessionExtranonce (Data, 1..8 bytes per Appendix B.1)
        if (!capnp_resolve_data_copy(words, total_words, ptr_base + 2,
                                     resp->session_extranonce, sizeof(resp->session_extranonce),
                                     &resp->session_extranonce_len)) {
            log_decode_failure("RegisterResponse (sessionExtranonce > 8)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }

        // ptr 3: rejectReason (Text, optional)
        if (!capnp_resolve_text(words, total_words, ptr_base + 3, resp->reject_reason, sizeof(resp->reject_reason))) {
            log_decode_failure("RegisterResponse (rejectReason)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }
    } else {
        // Legacy 3-pointer schema (ptr 0: serverAgent, ptr 1: sessionExtranonce, ptr 2: rejectReason)
        resp->server_identity[0] = '\0';
        if (!capnp_resolve_text(words, total_words, ptr_base + 0, resp->server_agent, sizeof(resp->server_agent))) {
            log_decode_failure("RegisterResponse (serverAgent)", payload, payload_len);
            return ESP_ERR_INVALID_SIZE;
        }

        if (ptr_words >= 2) {
            if (!capnp_resolve_data_copy(words, total_words, ptr_base + 1,
                                         resp->session_extranonce, sizeof(resp->session_extranonce),
                                         &resp->session_extranonce_len)) {
                log_decode_failure("RegisterResponse (sessionExtranonce > 8)", payload, payload_len);
                return ESP_ERR_INVALID_SIZE;
            }
        }

        if (ptr_words >= 3) {
            if (!capnp_resolve_text(words, total_words, ptr_base + 2, resp->reject_reason, sizeof(resp->reject_reason))) {
                log_decode_failure("RegisterResponse (rejectReason)", payload, payload_len);
                return ESP_ERR_INVALID_SIZE;
            }
        }
    }

    if (resp->status == STRATUM_LOCAL_REG_ACCEPTED && resp->session_extranonce_len == 0) {
        log_decode_failure("RegisterResponse (empty sessionExtranonce on ACCEPTED)", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_job(const uint8_t *payload, size_t payload_len,
                                   stratum_local_job_t *job)
{
    if (!payload || !job || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t total_words = 0;
    size_t payload_ptr_idx = 0;
    if (!resolve_envelope_payload_ptr(payload, payload_len, STRATUM_LOCAL_MSG_MINING_JOB,
                                      &total_words, &payload_ptr_idx)) {
        log_decode_failure("MiningJob", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(job, 0, sizeof(*job));
    const uint64_t *words = (const uint64_t *)payload;

    // Pointer to MiningJob struct (8 data words + 6 pointer words)
    size_t struct_idx = 0;
    size_t ptr_base = 0;
    if (!capnp_resolve_struct(words, total_words, payload_ptr_idx, 8, 6, &struct_idx, &ptr_base, NULL)) {
        log_decode_failure("MiningJob (struct)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // Data section (8 words = 64 bytes)
    const uint8_t *d = (const uint8_t *)&words[struct_idx];
    job->job_id = capnp_read_u32_le(d);                         // Word 0 (bytes 0..3)
    job->version_rolling_mask = capnp_read_u32_le(d + 4);       // Word 0 (bytes 4..7)
    job->coinbase_version = capnp_read_u32_le(d + 8);           // Word 1 (bytes 8..11)
    job->coinbase_sequence = capnp_read_u32_le(d + 12);         // Word 1 (bytes 12..15)
    job->coinbase_locktime = capnp_read_u32_le(d + 16);         // Word 2 (bytes 16..19)
    job->template_vout_count = capnp_read_u16_le(d + 20);       // Word 2 (bytes 20..21)
    job->tx_count = capnp_read_u16_le(d + 22);                  // Word 2 (bytes 22..23)
    job->version = capnp_read_u32_le(d + 24);                   // Word 3 (bytes 24..27)
    job->ntime = capnp_read_u32_le(d + 28);                     // Word 3 (bytes 28..31)
    job->nbits = capnp_read_u32_le(d + 32);                     // Word 4 (bytes 32..35)
    job->height = capnp_read_u32_le(d + 36);                    // Word 4 (bytes 36..39)
    job->total_sats = capnp_read_u64_le(d + 40);                // Word 5 (bytes 40..47)
    job->unallocated_sats = capnp_read_u64_le(d + 48);          // Word 6 (bytes 48..55)
    job->coinbase_weight_budget = capnp_read_u32_le(d + 56);    // Word 7 (bytes 56..59)
    job->graffiti_budget = d[60];                               // Word 7 (byte 60)
    job->script_sig_len = d[61];                                // Word 7 (byte 61)

    if (job->script_sig_len == 1 || job->script_sig_len > STRATUM_LOCAL_MAX_SCRIPTSIG_LEN) {
        log_decode_failure("MiningJob (invalid scriptSigLen)", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    if (job->tx_count == 0) {
        log_decode_failure("MiningJob (txCount == 0)", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    // Pointer section (6 pointers at ptr_base .. ptr_base + 5)
    // ptr 0: scriptSigHead (Data, mandatory non-empty per Appendix B.1)
    if (!capnp_resolve_data_ptr(words, total_words, ptr_base + 0, &job->scriptsig_head, &job->scriptsig_head_len) ||
        job->scriptsig_head_len == 0) {
        log_decode_failure("MiningJob (scriptSigHead)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // ptr 1: templateGraffiti (Data, optional)
    if (!capnp_resolve_data_ptr(words, total_words, ptr_base + 1, &job->template_graffiti, &job->template_graffiti_len)) {
        log_decode_failure("MiningJob (templateGraffiti)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // ptr 2: scriptSigTail (Data, optional)
    if (!capnp_resolve_data_ptr(words, total_words, ptr_base + 2, &job->scriptsig_tail, &job->scriptsig_tail_len)) {
        log_decode_failure("MiningJob (scriptSigTail)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    // ptr 3: templateVouts (Data, mandatory non-empty and reward-balanced per Section 4.3 / Appendix B.1)
    if (!capnp_resolve_data_ptr(words, total_words, ptr_base + 3, &job->template_vouts, &job->template_vouts_len)) {
        log_decode_failure("MiningJob (templateVouts)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    uint64_t template_sats_sum = 0;
    if (!validate_template_vouts(job->template_vouts, job->template_vouts_len,
                                 job->template_vout_count, &template_sats_sum)) {
        log_decode_failure("MiningJob (malformed templateVouts)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }
    if (job->unallocated_sats > job->total_sats ||
        template_sats_sum > job->total_sats ||
        job->unallocated_sats + template_sats_sum != job->total_sats) {
        log_decode_failure("MiningJob (reward balance mismatch)", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    // ptr 4: merklePath (Data, concatenated 32-byte hashes, consistent with txCount)
    const uint8_t *merkle_data = NULL;
    size_t merkle_len = 0;
    if (!capnp_resolve_data_ptr(words, total_words, ptr_base + 4, &merkle_data, &merkle_len)) {
        log_decode_failure("MiningJob (merklePath ptr)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }
    if ((merkle_len % 32) != 0 ||
        (merkle_len / 32) > STRATUM_LOCAL_MAX_MERKLE_BRANCHES ||
        (merkle_len / 32) > MAX_MERKLE_BRANCHES) {
        log_decode_failure("MiningJob (merklePath invalid len)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }
    size_t branch_count = merkle_len / 32;
    if (branch_count != expected_merkle_depth(job->tx_count)) {
        log_decode_failure("MiningJob (merklePath/txCount mismatch)", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }
    job->merkle_path = merkle_data;
    job->merkle_path_count = branch_count;

    // ptr 5: prevHash (Data, MUST be exactly 32 bytes)
    if (!capnp_resolve_data_exact(words, total_words, ptr_base + 5, 32, &job->prev_hash)) {
        log_decode_failure("MiningJob (prevHash != 32)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_share_response(const uint8_t *payload, size_t payload_len,
                                              stratum_local_share_resp_t *resp)
{
    if (!payload || !resp || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t total_words = 0;
    size_t payload_ptr_idx = 0;
    if (!resolve_envelope_payload_ptr(payload, payload_len, STRATUM_LOCAL_MSG_SHARE_RESPONSE,
                                      &total_words, &payload_ptr_idx)) {
        log_decode_failure("ShareResponse", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(resp, 0, sizeof(*resp));
    const uint64_t *words = (const uint64_t *)payload;

    size_t struct_idx = 0;
    size_t ptr_base = 0;
    if (!capnp_resolve_struct(words, total_words, payload_ptr_idx, 1, 1, &struct_idx, &ptr_base, NULL)) {
        log_decode_failure("ShareResponse (struct)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    const uint8_t *d = (const uint8_t *)&words[struct_idx];
    resp->share_id = d[0];
    resp->block_found = ((d[1] & 1) != 0);
    resp->status = (stratum_local_share_status_t)capnp_read_u16_le(d + 2);
    resp->job_id = capnp_read_u32_le(d + 4);

    if (!capnp_resolve_text(words, total_words, ptr_base + 0, resp->reason, sizeof(resp->reason))) {
        log_decode_failure("ShareResponse (reason)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_set_target(const uint8_t *payload, size_t payload_len,
                                          stratum_local_set_target_t *target)
{
    if (!payload || !target || payload_len < 32 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t total_words = 0;
    size_t payload_ptr_idx = 0;
    if (!resolve_envelope_payload_ptr(payload, payload_len, STRATUM_LOCAL_MSG_SET_TARGET,
                                      &total_words, &payload_ptr_idx)) {
        log_decode_failure("SetTarget", payload, payload_len);
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(target, 0, sizeof(*target));
    const uint64_t *words = (const uint64_t *)payload;

    size_t struct_idx = 0;
    size_t ptr_base = 0;
    if (!capnp_resolve_struct(words, total_words, payload_ptr_idx, 0, 1, &struct_idx, &ptr_base, NULL)) {
        log_decode_failure("SetTarget (struct)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }

    const uint8_t *tgt_ptr = NULL;
    if (!capnp_resolve_data_exact(words, total_words, ptr_base + 0, 32, &tgt_ptr)) {
        log_decode_failure("SetTarget (target len != 32)", payload, payload_len);
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(target->target, tgt_ptr, 32);
    return ESP_OK;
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

    // Word 5 & 6: userIdentity and userAgent Text Pointers (payloads at Word 7+)
    size_t cur_word = 7;
    capnp_append_text(words, total_words, 5, &cur_word, user);
    capnp_append_text(words, total_words, 6, &cur_word, agent);

    // Word 0: Stream Header [0, seg0_words] (written last using actual word count)
    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));

    return total_bytes;
}

size_t stratum_local_encode_submit_share(const stratum_local_submit_share_t *share,
                                         uint8_t *out_buf, size_t out_cap)
{
    if (!share || !out_buf || !share->miner_extranonce || share->miner_extranonce_len == 0 ||
        ((uintptr_t)out_buf & 0x7) != 0) return 0;

    size_t miner_extranonce_len = share->miner_extranonce_len;
    size_t miner_extranonce_words = (miner_extranonce_len + 7) / 8;

    size_t miner_graffiti_len = share->miner_graffiti_len;
    size_t miner_graffiti_words = (miner_graffiti_len + 7) / 8;
    bool has_miner_graffiti = (miner_graffiti_len > 0 && share->miner_graffiti != NULL);

    size_t miner_vouts_len = share->miner_vouts_len;
    size_t miner_vouts_words = (miner_vouts_len + 7) / 8;
    bool has_miner_vouts = (share->miner_vout_count > 0 && miner_vouts_len > 0 && share->miner_vouts != NULL);

    // Total words:
    // Header (1) + Root ptr (1) + Union disc (1) + SubmitShare struct ptr (1) +
    // SubmitShare data (3) + SubmitShare ptrs (3) = 10 words.
    // + miner_extranonce_words
    // + (has_miner_graffiti ? miner_graffiti_words : 0)
    // + (has_miner_vouts ? miner_vouts_words : 0)
    size_t total_words = 10 + miner_extranonce_words +
                         (has_miner_graffiti ? miner_graffiti_words : 0) +
                         (has_miner_vouts ? miner_vouts_words : 0);
    size_t total_bytes = total_words * 8;
    if (out_cap < total_bytes) return 0;

    memset(out_buf, 0, total_bytes);
    uint64_t *words = (uint64_t *)out_buf;

    // Word 1: Root Struct Pointer (StratumMessage: data=1, ptr=1, offset=0)
    words[1] = capnp_make_struct_ptr(0, 1, 1);

    // Word 2: StratumMessage Data Section: discriminant = 3 (SubmitShare)
    words[2] = 3;

    // Word 3: Pointer to SubmitShare (data=3, ptr=3, offset=0)
    words[3] = capnp_make_struct_ptr(0, 3, 3);

    // Word 4: shareId (uint8, byte 0) + padding (byte 1) + minerVoutCount (uint16, bytes 2..3) + jobId (uint32, bytes 4..7)
    words[4] = (uint64_t)share->share_id | ((uint64_t)share->miner_vout_count << 16) | ((uint64_t)share->job_id << 32);

    // Word 5: nonce (uint32, bytes 0..3) + ntime (uint32, bytes 4..7)
    words[5] = (uint64_t)share->nonce | ((uint64_t)share->ntime << 32);

    // Word 6: version (uint32, bytes 0..3) + coinbaseWeightNeed (uint32, bytes 4..7)
    words[6] = (uint64_t)share->version | ((uint64_t)share->coinbase_weight_need << 32);

    // Word 7, 8, 9: minerExtranonce, minerGraffiti, minerVouts Data Pointers (payloads at Word 10+)
    size_t cur_word = 10;
    capnp_append_data(words, total_words, 7, &cur_word, share->miner_extranonce, share->miner_extranonce_len);
    capnp_append_data(words, total_words, 8, &cur_word, has_miner_graffiti ? share->miner_graffiti : NULL, has_miner_graffiti ? share->miner_graffiti_len : 0);
    capnp_append_data(words, total_words, 9, &cur_word, has_miner_vouts ? share->miner_vouts : NULL, has_miner_vouts ? share->miner_vouts_len : 0);

    // Word 0: Stream Header (written last with exact total_words)
    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));

    return total_bytes;
}

