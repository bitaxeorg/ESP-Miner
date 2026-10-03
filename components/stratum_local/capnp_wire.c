#include "capnp_wire.h"
#include "esp_log.h"
#include <string.h>
#include <inttypes.h>

static const char *TAG = "capnp_wire";

esp_err_t capnp_parse_single_segment_header(const uint8_t *payload, size_t payload_len, size_t *out_seg_words)
{
    if (!payload || payload_len < 8 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t num_segs_minus_1 = capnp_read_u32_le(payload);
    if (num_segs_minus_1 != 0) {
        return ESP_ERR_NOT_SUPPORTED; // Only single-segment streams supported
    }

    uint32_t seg_words = capnp_read_u32_le(payload + 4);
    if ((size_t)(seg_words + 1) * 8 > payload_len) {
        return ESP_ERR_INVALID_SIZE;
    }

    if (out_seg_words) {
        *out_seg_words = seg_words;
    }
    return ESP_OK;
}

bool capnp_resolve_struct_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                             size_t min_needed_words, size_t *out_struct_idx)
{
    if (!words || ptr_idx >= total_words || !out_struct_idx) {
        return false;
    }

    uint64_t ptr = words[ptr_idx];
    if (capnp_ptr_type(ptr) != CAPNP_PTR_STRUCT) {
        return false;
    }

    int32_t offset = capnp_ptr_offset(ptr);
    int64_t target = (int64_t)ptr_idx + 1 + offset;
    if (target < 0 || (size_t)target >= total_words) {
        return false;
    }

    if (min_needed_words > 0 && ((size_t)target + min_needed_words > total_words)) {
        return false;
    }

    *out_struct_idx = (size_t)target;
    return true;
}

bool capnp_resolve_data_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                            const uint8_t **out_data, size_t *out_len)
{
    if (!words || ptr_idx >= total_words || !out_data || !out_len) {
        return false;
    }

    uint64_t ptr = words[ptr_idx];
    if (ptr == 0) {
        // BIP Appendix B / Cap'n Proto: Null Data pointer resolves to empty
        *out_data = NULL;
        *out_len = 0;
        return true;
    }

    if (capnp_ptr_type(ptr) != CAPNP_PTR_LIST) {
        return false;
    }

    if (capnp_list_elem_size(ptr) != CAPNP_ELEM_SIZE_1BYTE) {
        return false;
    }

    int32_t offset = capnp_ptr_offset(ptr);
    int64_t target = (int64_t)ptr_idx + 1 + offset;
    if (target < 0 || (size_t)target >= total_words) {
        return false;
    }

    uint32_t count = capnp_list_elem_count(ptr);
    size_t available_bytes = (total_words - (size_t)target) * 8;
    if (count > available_bytes) {
        return false;
    }

    *out_data = (const uint8_t *)&words[(size_t)target];
    *out_len = count;
    return true;
}

bool capnp_resolve_composite_list_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                                      size_t *out_tag_idx, uint32_t *out_elem_count)
{
    if (!words || ptr_idx >= total_words || !out_tag_idx || !out_elem_count) {
        return false;
    }

    uint64_t ptr = words[ptr_idx];
    if (capnp_ptr_type(ptr) != CAPNP_PTR_LIST) {
        return false;
    }

    if (capnp_list_elem_size(ptr) != CAPNP_ELEM_SIZE_COMPOSITE) {
        return false;
    }

    int32_t offset = capnp_ptr_offset(ptr);
    int64_t target = (int64_t)ptr_idx + 1 + offset;
    if (target < 0 || (size_t)target >= total_words) {
        return false;
    }

    uint64_t tag_word = words[(size_t)target];
    uint32_t elem_count = (uint32_t)(tag_word & 0xfffffffcULL) >> 2;

    *out_tag_idx = (size_t)target;
    *out_elem_count = elem_count;
    return true;
}

bool capnp_resolve_data_list_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                                 size_t *out_first_elem_ptr_idx, uint32_t *out_count)
{
    if (!words || ptr_idx >= total_words || !out_first_elem_ptr_idx || !out_count) {
        return false;
    }

    uint64_t ptr = words[ptr_idx];
    if (ptr == 0) {
        // BIP Appendix B / Cap'n Proto: Null list resolves to empty list
        *out_first_elem_ptr_idx = 0;
        *out_count = 0;
        return true;
    }

    if (capnp_ptr_type(ptr) != CAPNP_PTR_LIST) {
        return false;
    }

    capnp_elem_size_t es = capnp_list_elem_size(ptr);
    uint32_t elem_count = capnp_list_elem_count(ptr);

    // Empty list handling (can point to end of segment or have count 0)
    if (elem_count == 0 && es != CAPNP_ELEM_SIZE_COMPOSITE) {
        *out_first_elem_ptr_idx = 0;
        *out_count = 0;
        return true;
    }

    int32_t offset = capnp_ptr_offset(ptr);
    int64_t target = (int64_t)ptr_idx + 1 + offset;
    if (target < 0 || (size_t)target >= total_words) {
        return false;
    }

    if (es == CAPNP_ELEM_SIZE_COMPOSITE) {
        uint64_t tag_word = words[(size_t)target];
        uint32_t count = (uint32_t)(tag_word & 0xfffffffcULL) >> 2;
        if ((size_t)target + 1 > total_words) {
            return false;
        }
        *out_first_elem_ptr_idx = (size_t)target + 1;
        *out_count = count;
        return true;
    } else if (es == CAPNP_ELEM_SIZE_POINTER) {
        uint32_t count = elem_count;
        if ((size_t)target + count > total_words) {
            return false;
        }
        *out_first_elem_ptr_idx = (size_t)target;
        *out_count = count;
        return true;
    }

    return false;
}


int capnp_read_exact(esp_transport_handle_t transport, uint8_t *buf, size_t len, int timeout_ms)
{
    size_t total = 0;
    while (total < len) {
        int r = esp_transport_read(transport, (char *)(buf + total), len - total, timeout_ms);
        if (r <= 0) return -1;
        total += r;
    }
    return (int)total;
}

esp_err_t capnp_read_frame(esp_transport_handle_t transport,
                           uint8_t *buf, size_t buf_cap,
                           int timeout_ms, size_t *out_len)
{
    if (!transport || !buf || buf_cap < 8 || !out_len || ((uintptr_t)buf & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    // 1. Read 4-byte big-endian length prefix
    uint8_t len_buf[4];
    int r = esp_transport_read(transport, (char *)len_buf, 4, timeout_ms);
    if (r <= 0) return (r == 0) ? ESP_ERR_TIMEOUT : ESP_FAIL;
    if (r < 4) {
        if (capnp_read_exact(transport, len_buf + r, 4 - r, timeout_ms) < 0) {
            ESP_LOGE(TAG, "Failed reading length prefix bytes; framing desynced");
            return ESP_FAIL;
        }
    }

    uint32_t frame_len = ((uint32_t)len_buf[0] << 24) |
                         ((uint32_t)len_buf[1] << 16) |
                         ((uint32_t)len_buf[2] << 8)  |
                         ((uint32_t)len_buf[3]);

    if (frame_len == 0 || frame_len > CAPNP_MAX_FRAME_SIZE || frame_len > buf_cap) {
        ESP_LOGE(TAG, "Invalid frame length %" PRIu32 " (max=%u, buf_cap=%zu) - framing desynced, connection must be dropped",
                 frame_len, CAPNP_MAX_FRAME_SIZE, buf_cap);
        return ESP_ERR_INVALID_SIZE;
    }

    // 2. Read exact frame payload
    if (capnp_read_exact(transport, buf, frame_len, timeout_ms) < 0) {
        ESP_LOGE(TAG, "Failed reading complete frame body (len=%" PRIu32 ") - framing desynced, connection must be dropped", frame_len);
        return ESP_FAIL;
    }

    *out_len = frame_len;
    return ESP_OK;
}

esp_err_t capnp_write_frame(esp_transport_handle_t transport,
                            const uint8_t *payload, size_t payload_len,
                            int timeout_ms)
{
    if (!transport || !payload || payload_len == 0 || payload_len > CAPNP_MAX_FRAME_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }

    // Always combine the 4-byte length prefix and payload into a single write call.
    // This guarantees frames are never split across separate TCP segments or separate
    // TLS records, preventing Nagle/delayed-ACK stalls and receiver reassembly overhead.
    size_t total = payload_len + 4;
    uint8_t stack_buf[1024] __attribute__((aligned(4)));
    uint8_t *frame = (total <= sizeof(stack_buf)) ? stack_buf : (uint8_t *)malloc(total);
    if (!frame) {
        return ESP_ERR_NO_MEM;
    }

    frame[0] = (uint8_t)(payload_len >> 24);
    frame[1] = (uint8_t)(payload_len >> 16);
    frame[2] = (uint8_t)(payload_len >> 8);
    frame[3] = (uint8_t)(payload_len);
    memcpy(frame + 4, payload, payload_len);

    int written = esp_transport_write(transport, (const char *)frame, (int)total, timeout_ms);
    if (frame != stack_buf) {
        free(frame);
    }

    return (written == (int)total) ? ESP_OK : ESP_FAIL;
}
