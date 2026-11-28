#include "capnp_wire.h"
#include "esp_log.h"
#include <string.h>
#include <inttypes.h>

static const char *TAG = "capnp_wire";

esp_err_t capnp_parse_single_segment_header(const uint8_t *payload, size_t payload_len, size_t *out_seg_words)
{
    if (!payload || payload_len < 8 || (payload_len % 8) != 0 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t num_segs_minus_1 = capnp_read_u32_le(payload);
    if (num_segs_minus_1 != 0) {
        return ESP_ERR_NOT_SUPPORTED; // Only single-segment streams supported
    }

    uint32_t seg_words = capnp_read_u32_le(payload + 4);
    size_t max_seg_words = (payload_len / 8) - 1;
    if (seg_words == 0 || seg_words > max_seg_words) {
        return ESP_ERR_INVALID_SIZE;
    }

    if (out_seg_words) {
        *out_seg_words = seg_words;
    }
    return ESP_OK;
}

bool capnp_resolve_struct(const uint64_t *words, size_t total_words, size_t ptr_idx,
                          uint16_t min_data_words, uint16_t min_ptr_words,
                          size_t *out_data_idx, size_t *out_ptr_base, uint16_t *out_ptr_words)
{
    if (!words || ptr_idx >= total_words || !out_data_idx) {
        return false;
    }

    uint64_t ptr = words[ptr_idx];
    if (capnp_ptr_type(ptr) != CAPNP_PTR_STRUCT) {
        return false;
    }

    uint16_t data_words = capnp_struct_data_words(ptr);
    uint16_t ptr_words = capnp_struct_ptr_words(ptr);
    if (data_words < min_data_words || ptr_words < min_ptr_words) {
        return false;
    }

    int32_t offset = capnp_ptr_offset(ptr);
    int64_t target = (int64_t)ptr_idx + 1 + offset;
    if (target < 0 || (size_t)target >= total_words) {
        return false;
    }

    size_t needed_words = (size_t)data_words + ptr_words;
    if ((size_t)target + needed_words > total_words) {
        return false;
    }

    *out_data_idx = (size_t)target;
    if (out_ptr_base) {
        *out_ptr_base = (size_t)target + data_words;
    }
    if (out_ptr_words) {
        *out_ptr_words = ptr_words;
    }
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

    *out_data = (count > 0) ? (const uint8_t *)&words[(size_t)target] : NULL;
    *out_len = count;
    return true;
}

bool capnp_resolve_data_exact(const uint64_t *words, size_t total_words, size_t ptr_idx,
                              size_t expected_len, const uint8_t **out_data)
{
    if (!out_data || expected_len == 0) {
        return false;
    }
    const uint8_t *data = NULL;
    size_t len = 0;
    if (!capnp_resolve_data_ptr(words, total_words, ptr_idx, &data, &len)) {
        return false;
    }
    if (len != expected_len || !data) {
        return false;
    }
    *out_data = data;
    return true;
}

bool capnp_resolve_data_copy(const uint64_t *words, size_t total_words, size_t ptr_idx,
                             uint8_t *out_buf, size_t buf_cap, size_t *out_len)
{
    if (!out_buf || buf_cap == 0 || !out_len) {
        return false;
    }
    *out_len = 0;

    const uint8_t *data = NULL;
    size_t len = 0;
    if (!capnp_resolve_data_ptr(words, total_words, ptr_idx, &data, &len)) {
        return false;
    }
    if (!data || len == 0) {
        return true;
    }
    if (len > buf_cap) {
        return false;
    }
    memcpy(out_buf, data, len);
    *out_len = len;
    return true;
}


bool capnp_resolve_text(const uint64_t *words, size_t total_words, size_t ptr_idx,
                        char *out_buf, size_t buf_cap)
{
    if (!out_buf || buf_cap == 0) {
        return false;
    }
    out_buf[0] = '\0';

    const uint8_t *data = NULL;
    size_t len = 0;
    if (!capnp_resolve_data_ptr(words, total_words, ptr_idx, &data, &len)) {
        return false;
    }
    if (!data || len == 0) {
        return true;
    }

    if (data[len - 1] == '\0') {
        len--;
    }
    size_t to_copy = (len < buf_cap - 1) ? len : buf_cap - 1;
    memcpy(out_buf, data, to_copy);
    out_buf[to_copy] = '\0';
    return true;
}

bool capnp_append_data(uint64_t *words, size_t total_words, size_t ptr_idx,
                       size_t *cur_word, const uint8_t *data, size_t data_len)
{
    if (!words || !cur_word || ptr_idx >= total_words) {
        return false;
    }
    if (!data || data_len == 0) {
        words[ptr_idx] = 0;
        return true;
    }
    size_t needed_words = (data_len + 7) / 8;
    if (*cur_word + needed_words > total_words || *cur_word <= ptr_idx) {
        return false;
    }
    int32_t offset = (int32_t)(*cur_word) - (int32_t)(ptr_idx + 1);
    words[ptr_idx] = capnp_make_list_ptr(offset, CAPNP_ELEM_SIZE_1BYTE, (uint32_t)data_len);
    memcpy(&words[*cur_word], data, data_len);
    *cur_word += needed_words;
    return true;
}

bool capnp_append_text(uint64_t *words, size_t total_words, size_t ptr_idx,
                       size_t *cur_word, const char *str)
{
    if (!words || !cur_word || ptr_idx >= total_words) {
        return false;
    }
    if (!str) {
        words[ptr_idx] = 0;
        return true;
    }
    size_t len_with_null = strlen(str) + 1;
    return capnp_append_data(words, total_words, ptr_idx, cur_word, (const uint8_t *)str, len_with_null);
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
    uint8_t stack_buf[256] __attribute__((aligned(4)));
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
