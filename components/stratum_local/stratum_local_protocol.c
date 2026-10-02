#include "stratum_local_protocol.h"
#include <string.h>

stratum_local_msg_type_t stratum_local_get_msg_type(const uint8_t *payload, size_t payload_len)
{
    if (!payload || payload_len < 24) {
        return STRATUM_LOCAL_MSG_UNKNOWN;
    }

    size_t seg_words = 0;
    if (capnp_parse_single_segment_header(payload, payload_len, &seg_words) != ESP_OK) {
        return STRATUM_LOCAL_MSG_UNKNOWN;
    }

    // Root pointer is Word 1 (bytes 8..15).
    // Word 2 (bytes 16..23) is StratumMessage union discriminant.
    uint16_t disc = capnp_read_u16_le(payload + 16);
    if (disc <= 5) {
        return (stratum_local_msg_type_t)disc;
    }
    return STRATUM_LOCAL_MSG_UNKNOWN;
}

esp_err_t stratum_local_decode_register_response(const uint8_t *payload, size_t payload_len,
                                                 stratum_local_register_resp_t *resp)
{
    if (!payload || !resp || payload_len < 32) return ESP_ERR_INVALID_ARG;
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_REGISTER_RESPONSE) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(resp, 0, sizeof(*resp));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    // Word 3: pointer to RegisterResponse struct (1 data word + 3 pointer words = 4 words)
    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 4, &struct_idx)) {
        return ESP_ERR_INVALID_SIZE;
    }

    // RegisterResponse data section (1 word)
    const uint8_t *data = (const uint8_t *)&words[struct_idx];
    resp->status = (stratum_local_reg_status_t)capnp_read_u16_le(data);
    resp->max_scriptsig_len = data[2] ? data[2] : 100;
    resp->session_id = capnp_read_u32_le(data + 4);

    // RegisterResponse pointer section (3 pointers)
    size_t ptr_base = struct_idx + 1; // 1 data word
    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;

    // ptr 0: reason (Text)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base, &ptr_data, &ptr_len)) {
        size_t cpy = (ptr_len < sizeof(resp->reason) - 1) ? ptr_len : sizeof(resp->reason) - 1;
        memcpy(resp->reason, ptr_data, cpy);
        resp->reason[cpy] = '\0';
    }

    // ptr 1: extranoncePrefix (Data)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 1, &ptr_data, &ptr_len)) {
        size_t cpy = (ptr_len < sizeof(resp->extranonce_prefix)) ? ptr_len : sizeof(resp->extranonce_prefix);
        memcpy(resp->extranonce_prefix, ptr_data, cpy);
        resp->extranonce_prefix_len = cpy;
    }

    // ptr 2: initialTarget (Data)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 2, &ptr_data, &ptr_len)) {
        if (ptr_len >= 32) {
            memcpy(resp->initial_target, ptr_data, 32);
        }
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_job(const uint8_t *payload, size_t payload_len,
                                   stratum_local_job_t *job)
{
    if (!payload || !job || payload_len < 32) return ESP_ERR_INVALID_ARG;
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_MINING_JOB) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(job, 0, sizeof(*job));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    // Word 3: pointer to MiningJob struct (5 data words + 5 pointer words = 10 words)
    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 10, &struct_idx)) {
        return ESP_ERR_INVALID_SIZE;
    }

    // Data section (5 words at struct_idx .. struct_idx + 4)
    const uint8_t *d = (const uint8_t *)&words[struct_idx];
    job->job_id = capnp_read_u64_le(d);                         // Word 0 (bytes 0..7)
    job->clean_jobs = (d[8] != 0);                              // Word 1 (byte 8)
    job->version_rolling_mask = capnp_read_u32_le(d + 12);      // Word 1 (bytes 12..15)
    job->version = capnp_read_u32_le(d + 16);                   // Word 2 (bytes 16..19)
    job->nbits = capnp_read_u32_le(d + 20);                     // Word 2 (bytes 20..23)
    job->min_ntime = capnp_read_u32_le(d + 24);                 // Word 3 (bytes 24..27)
    job->height = capnp_read_u32_le(d + 28);                    // Word 3 (bytes 28..31)
    job->unallocated_reward_sats = capnp_read_u64_le(d + 32);   // Word 4 (bytes 32..39)

    // Pointer section (5 pointers at struct_idx + 5 .. struct_idx + 9)
    size_t ptr_base = struct_idx + 5;
    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;

    // ptr 0: prevHash (Data, 32 bytes)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base, &ptr_data, &ptr_len) && ptr_len >= 32) {
        memcpy(job->prev_hash, ptr_data, 32);
    }

    // ptr 1: merklePath (List of Data)
    size_t mp_first_ptr = 0;
    uint32_t branch_count = 0;
    if (capnp_resolve_data_list_ptr(words, total_words, ptr_base + 1, &mp_first_ptr, &branch_count)) {
        if (branch_count > STRATUM_LOCAL_MAX_MERKLE_PATH) branch_count = STRATUM_LOCAL_MAX_MERKLE_PATH;

        for (uint32_t i = 0; i < branch_count; ++i) {
            size_t branch_ptr_idx = mp_first_ptr + i;
            const uint8_t *b_data = NULL;
            size_t b_len = 0;
            if (capnp_resolve_data_ptr(words, total_words, branch_ptr_idx, &b_data, &b_len) && b_len >= 32) {
                memcpy(job->merkle_path[i], b_data, 32);
                job->merkle_path_count++;
            }
        }
    }

    // ptr 2: scriptSigPrefix (Data)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 2, &ptr_data, &ptr_len)) {
        size_t cpy = (ptr_len < sizeof(job->script_sig_prefix)) ? ptr_len : sizeof(job->script_sig_prefix);
        memcpy(job->script_sig_prefix, ptr_data, cpy);
        job->script_sig_prefix_len = cpy;
    }

    // ptr 3: witnessReserved (Data, 32 bytes)
    if (capnp_resolve_data_ptr(words, total_words, ptr_base + 3, &ptr_data, &ptr_len)) {
        memcpy(job->witness_reserved, ptr_data, 32);
    }

    // ptr 4: requiredOutputs (List of Data)
    size_t req_first_ptr = 0;
    uint32_t out_count = 0;
    if (capnp_resolve_data_list_ptr(words, total_words, ptr_base + 4, &req_first_ptr, &out_count)) {
        if (out_count > STRATUM_LOCAL_MAX_OUTPUTS) out_count = STRATUM_LOCAL_MAX_OUTPUTS;

        size_t dest_pos = 0;
        for (uint32_t i = 0; i < out_count; ++i) {
            size_t out_ptr_idx = req_first_ptr + i;
            const uint8_t *o_data = NULL;
            size_t o_len = 0;
            if (capnp_resolve_data_ptr(words, total_words, out_ptr_idx, &o_data, &o_len)) {
                if (dest_pos + o_len <= sizeof(job->required_outputs)) {
                    memcpy(job->required_outputs + dest_pos, o_data, o_len);
                    dest_pos += o_len;
                    job->required_outputs_count++;
                }
            }
        }
        job->required_outputs_len = dest_pos;
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_share_response(const uint8_t *payload, size_t payload_len,
                                              stratum_local_share_resp_t *resp)
{
    if (!payload || !resp || payload_len < 32) return ESP_ERR_INVALID_ARG;
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_SHARE_RESPONSE) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(resp, 0, sizeof(*resp));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 3, &struct_idx)) {
        return ESP_ERR_INVALID_SIZE; // 2 data words + 1 pointer word
    }

    const uint8_t *d = (const uint8_t *)&words[struct_idx];
    resp->share_id = capnp_read_u32_le(d);
    resp->status = (stratum_local_share_status_t)capnp_read_u16_le(d + 4);
    resp->block_found = (d[6] != 0);
    resp->job_id = capnp_read_u64_le(d + 8);

    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;
    if (capnp_resolve_data_ptr(words, total_words, struct_idx + 2, &ptr_data, &ptr_len)) {
        size_t cpy = (ptr_len < sizeof(resp->reason) - 1) ? ptr_len : sizeof(resp->reason) - 1;
        memcpy(resp->reason, ptr_data, cpy);
        resp->reason[cpy] = '\0';
    }

    return ESP_OK;
}

esp_err_t stratum_local_decode_set_target(const uint8_t *payload, size_t payload_len,
                                          stratum_local_set_target_t *target)
{
    if (!payload || !target || payload_len < 32) return ESP_ERR_INVALID_ARG;
    if (stratum_local_get_msg_type(payload, payload_len) != STRATUM_LOCAL_MSG_SET_TARGET) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    memset(target, 0, sizeof(*target));
    const uint64_t *words = (const uint64_t *)payload;
    size_t total_words = payload_len / 8;

    size_t struct_idx = 0;
    if (!capnp_resolve_struct_ptr(words, total_words, 3, 1, &struct_idx)) {
        return ESP_ERR_INVALID_SIZE;
    }

    // SetTarget: 0 data words, 1 pointer word at struct_idx
    const uint8_t *ptr_data = NULL;
    size_t ptr_len = 0;
    if (capnp_resolve_data_ptr(words, total_words, struct_idx, &ptr_data, &ptr_len) && ptr_len >= 32) {
        memcpy(target->target, ptr_data, 32);
        return ESP_OK;
    }

    return ESP_FAIL;
}

size_t stratum_local_encode_register_request(const stratum_local_register_req_t *req,
                                             uint8_t *out_buf, size_t out_cap)
{
    if (!req || !out_buf || out_cap < 80) return 0;

    const char *user = req->user_identity ? req->user_identity : "worker";
    const char *vendor = req->vendor ? req->vendor : "Bitaxe";

    size_t user_len = strlen(user) + 1;     // include null byte for Cap'n Proto Text
    size_t vendor_len = strlen(vendor) + 1;

    size_t user_words = (user_len + 7) / 8;
    size_t vendor_words = (vendor_len + 7) / 8;

    size_t total_words = 1 + 1 + 1 + 1 + 1 + 1 + 1 + user_words + vendor_words; // stream_hdr(1) + root(1) + union_data(1) + union_ptr(1) + reg_data(1) + reg_ptr(2) + blobs
    size_t total_bytes = total_words * 8;
    if (out_cap < total_bytes) return 0;

    memset(out_buf, 0, total_bytes);
    uint64_t *words = (uint64_t *)out_buf;

    // Word 0: Stream Header [0, seg0_words]
    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));

    // Word 1: Root Struct Pointer (StratumMessage: data=1, ptr=1, offset=0)
    words[1] = capnp_make_struct_ptr(0, 1, 1);

    // Word 2: StratumMessage Data Section: discriminant = 0 (RegisterRequest)
    words[2] = 0;

    // Word 3: StratumMessage Pointer Section: points to RegisterRequest (data=1, ptr=2, offset=0)
    words[3] = capnp_make_struct_ptr(0, 1, 2);

    // Word 4: RegisterRequest Data Section: nominalHashRate (float32 at bytes 0..3)
    uint32_t hr_bits;
    memcpy(&hr_bits, &req->nominal_hash_rate, 4);
    words[4] = hr_bits;

    // Word 5: userIdentity Text Pointer -> points to Word 7
    // offset = 7 - (5 + 1) = 1
    words[5] = capnp_make_list_ptr(1, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)user_len);

    // Word 6: vendor Text Pointer -> points to Word 7 + user_words
    // offset = (7 + user_words) - (6 + 1) = user_words
    words[6] = capnp_make_list_ptr((int32_t)user_words, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)vendor_len);

    // Word 7+: Copy string data
    memcpy(&words[7], user, strlen(user));
    memcpy(&words[7 + user_words], vendor, strlen(vendor));

    return total_bytes;
}

size_t stratum_local_encode_submit_share(const stratum_local_submit_share_t *share,
                                         uint8_t *out_buf, size_t out_cap)
{
    if (!share || !out_buf || out_cap < 96) return 0;

    size_t enonce_len = share->extranonce_len;
    size_t enonce_words = (enonce_len + 7) / 8;

    size_t payout_len = share->payout_outputs_len;
    size_t payout_words = (payout_len + 7) / 8;
    bool has_payout = (share->payout_outputs_count > 0 && payout_len > 0 && share->payout_outputs != NULL);

    // Total words:
    // Header (1) + Root ptr (1) + Union disc (1) + SubmitShare ptr (1) +
    // SubmitShare data (3) + SubmitShare ptrs (2) = 9 words.
    // + enonce_words
    // + (has_payout ? (1 + payout_words) : 0)  // 1 pointer for List(Data) + serialized TxOut words
    size_t total_words = 9 + enonce_words + (has_payout ? (1 + payout_words) : 0);
    size_t total_bytes = total_words * 8;
    if (out_cap < total_bytes) return 0;

    memset(out_buf, 0, total_bytes);
    uint64_t *words = (uint64_t *)out_buf;

    // Word 0: Stream Header
    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));

    // Word 1: Root Struct Pointer (StratumMessage: data=1, ptr=1, offset=0)
    words[1] = capnp_make_struct_ptr(0, 1, 1);

    // Word 2: StratumMessage Data Section: discriminant = 3 (SubmitShare)
    words[2] = 3;

    // Word 3: Pointer to SubmitShare (data=3, ptr=2, offset=0)
    words[3] = capnp_make_struct_ptr(0, 3, 2);

    // Word 4: shareId (uint32) + nonce (uint32)
    words[4] = (uint64_t)share->share_id | ((uint64_t)share->nonce << 32);

    // Word 5: jobId (uint64)
    words[5] = share->job_id;

    // Word 6: ntime (uint32) + version (uint32)
    words[6] = (uint64_t)share->ntime | ((uint64_t)share->version << 32);

    // Word 7: extranonce Data Pointer -> points to Word 9
    // offset = 9 - (7 + 1) = 1
    words[7] = capnp_make_list_ptr(1, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)enonce_len);

    // Word 8: payoutOutputs List(Data) Pointer
    if (has_payout) {
        // Pointer list starts at Word (9 + enonce_words)
        // offset = (9 + enonce_words) - (8 + 1) = enonce_words
        words[8] = capnp_make_list_ptr((int32_t)enonce_words, CAPNP_ELEM_SIZE_POINTER, (uint32_t)share->payout_outputs_count);
    } else {
        words[8] = 0;
    }

    // Word 9+: Copy extranonce bytes
    if (enonce_len > 0 && share->extranonce) {
        memcpy(&words[9], share->extranonce, enonce_len);
    }

    // Payout outputs list and payload
    if (has_payout) {
        size_t payout_list_idx = 9 + enonce_words;
        // Pointer 0 in payoutOutputs list points to the data immediately following (offset = 0)
        words[payout_list_idx] = capnp_make_list_ptr(0, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)payout_len);
        memcpy(&words[payout_list_idx + 1], share->payout_outputs, payout_len);
    }

    return total_bytes;
}

