#include "capnp_wire.h"
#include "stratum_socket.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

static const char *TAG = "capnp_wire";
#define CAPNP_DYNAMIC_INITIAL_BUF_SIZE 4096U

esp_err_t capnp_parse_single_segment_header(const uint8_t *payload, size_t payload_len, size_t *out_seg_words)
{
    if (!payload || payload_len < 8 || (payload_len % 8) != 0 || ((uintptr_t)payload & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (payload_len > CAPNP_MAX_FRAME_SIZE) {
        return ESP_ERR_INVALID_SIZE;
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
    if (target < 0 || (size_t)target > total_words) {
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
    if (target < 0 || (size_t)target > total_words) {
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

static int capnp_read_exact(esp_transport_handle_t transport, uint8_t *buf, size_t len, int64_t deadline_us)
{
    size_t total = 0;
    while (total < len) {
        int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) return -1;
        int rem_ms = (int)((remaining_us + 999) / 1000);
        int r = esp_transport_read(transport, (char *)(buf + total), len - total, rem_ms);
        if (r <= 0) return -1;
        total += r;
    }
    return (int)total;
}

static esp_err_t capnp_read_header(esp_transport_handle_t transport,
                                   uint8_t header[8],
                                   size_t max_bytes,
                                   int timeout_ms,
                                   size_t *out_body_len,
                                   int64_t *out_deadline_us)
{
    int r = esp_transport_read(transport, (char *)header, 8, timeout_ms);
    if (r <= 0) return (r == 0) ? ESP_ERR_TIMEOUT : ESP_FAIL;
    int64_t deadline_us = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    if (r < 8) {
        if (capnp_read_exact(transport, header + r, 8 - r, deadline_us) < 0) {
            ESP_LOGE(TAG, "Failed reading Cap'n Proto stream header; framing desynced");
            return ESP_FAIL;
        }
    }

    uint32_t num_segs_minus_1 = capnp_read_u32_le(header);
    if (num_segs_minus_1 != 0) {
        ESP_LOGE(TAG, "Unsupported multi-segment frame (segmentCount - 1 = %" PRIu32 "); connection must be dropped",
                 num_segs_minus_1);
        return ESP_ERR_NOT_SUPPORTED;
    }

    uint32_t seg_words = capnp_read_u32_le(header + 4);
    size_t max_seg_words = (max_bytes / 8) - 1;
    if (seg_words == 0 || seg_words > max_seg_words) {
        ESP_LOGE(TAG, "Invalid frame segment word count %" PRIu32 " (max=%zu, max_bytes=%zu) - framing desynced, connection must be dropped",
                 seg_words, max_seg_words, max_bytes);
        return ESP_ERR_INVALID_SIZE;
    }

    *out_body_len = (size_t)seg_words * 8;
    *out_deadline_us = deadline_us;
    return ESP_OK;
}

esp_err_t capnp_read_frame(esp_transport_handle_t transport,
                           uint8_t *buf, size_t buf_cap,
                           int timeout_ms, size_t *out_len)
{
    if (!transport || !buf || buf_cap < 8 || !out_len || ((uintptr_t)buf & 0x7) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t max_bytes = (buf_cap < CAPNP_MAX_FRAME_SIZE) ? buf_cap : CAPNP_MAX_FRAME_SIZE;
    size_t body_len = 0;
    int64_t deadline_us = 0;
    esp_err_t err = capnp_read_header(transport, buf, max_bytes, timeout_ms, &body_len, &deadline_us);
    if (err != ESP_OK) {
        return err;
    }

    if (capnp_read_exact(transport, buf + 8, body_len, deadline_us) < 0) {
        ESP_LOGE(TAG, "Failed reading complete frame body (len=%zu) - framing desynced, connection must be dropped", body_len);
        return ESP_FAIL;
    }

    *out_len = 8 + body_len;
    return ESP_OK;
}

esp_err_t capnp_read_frame_dynamic(esp_transport_handle_t transport,
                                   uint8_t **buf, size_t *buf_cap,
                                   size_t max_frame_size,
                                   int timeout_ms, size_t *out_len)
{
    if (!transport || !buf || !buf_cap || !out_len || max_frame_size < 8) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t max_bytes = (max_frame_size < CAPNP_MAX_FRAME_SIZE) ? max_frame_size : CAPNP_MAX_FRAME_SIZE;
    uint8_t header[8];
    size_t body_len = 0;
    int64_t deadline_us = 0;
    esp_err_t err = capnp_read_header(transport, header, max_bytes, timeout_ms, &body_len, &deadline_us);
    if (err != ESP_OK) {
        return err;
    }

    size_t total_len = 8 + body_len;
    if (*buf == NULL || *buf_cap < total_len) {
        size_t new_cap = (total_len < CAPNP_DYNAMIC_INITIAL_BUF_SIZE) ? CAPNP_DYNAMIC_INITIAL_BUF_SIZE : total_len;
        if (new_cap > max_bytes) {
            new_cap = max_bytes;
        }
        uint8_t *new_buf = NULL;
        if (esp_psram_is_initialized()) {
            new_buf = heap_caps_aligned_alloc(8, new_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
        if (!new_buf) {
            new_buf = heap_caps_aligned_alloc(8, new_cap, MALLOC_CAP_8BIT);
        }
        if (!new_buf) {
            ESP_LOGE(TAG, "Failed to allocate %zu-byte frame RX buffer", new_cap);
            return ESP_ERR_NO_MEM;
        }
        free(*buf);
        *buf = new_buf;
        *buf_cap = new_cap;
    }

    memcpy(*buf, header, 8);
    if (capnp_read_exact(transport, *buf + 8, body_len, deadline_us) < 0) {
        ESP_LOGE(TAG, "Failed reading complete frame body (len=%zu) - framing desynced, connection must be dropped", body_len);
        return ESP_FAIL;
    }

    *out_len = total_len;
    return ESP_OK;
}

esp_err_t capnp_write_frame(esp_transport_handle_t transport,
                            const uint8_t *payload, size_t payload_len)
{
    if (!transport || !payload || payload_len < 8 || (payload_len % 8) != 0 ||
        payload_len > CAPNP_MAX_FRAME_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }

    int written = stratum_socket_send_all(transport, payload, (int)payload_len);
    return (written == (int)payload_len) ? ESP_OK : ESP_FAIL;
}
