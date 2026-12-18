#ifndef CAPNP_WIRE_H
#define CAPNP_WIRE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
#include "esp_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Protocol maximum frame size for Stratum Local (1 MiB, BIP Section 1.1).
 */
#define CAPNP_MAX_FRAME_SIZE 1048576

// Cap'n Proto Pointer Types (bits 0..1 of pointer word)
typedef enum {
    CAPNP_PTR_STRUCT = 0,
    CAPNP_PTR_LIST   = 1,
    CAPNP_PTR_FAR    = 2, // Unused in Stratum Local (single-segment only)
    CAPNP_PTR_OTHER  = 3  // Unused in Stratum Local (capabilities / RPC)
} capnp_ptr_type_t;

// Cap'n Proto List Element Sizes (bits 32..34 of list pointer word)
typedef enum {
    CAPNP_ELEM_SIZE_VOID      = 0, // Unused in Stratum Local
    CAPNP_ELEM_SIZE_1BIT      = 1, // Unused in Stratum Local
    CAPNP_ELEM_SIZE_1BYTE     = 2, // Data, Text (used in Stratum Local)
    CAPNP_ELEM_SIZE_2BYTE     = 3, // Unused in Stratum Local
    CAPNP_ELEM_SIZE_4BYTE     = 4, // Unused in Stratum Local
    CAPNP_ELEM_SIZE_8BYTE     = 5, // Unused in Stratum Local
    CAPNP_ELEM_SIZE_POINTER   = 6, // Unused in Stratum Local (raw Data blobs used)
    CAPNP_ELEM_SIZE_COMPOSITE = 7  // Unused in Stratum Local (raw Data blobs used)
} capnp_elem_size_t;

// --- Primitive Little-Endian Accessors ---

static inline uint16_t capnp_read_u16_le(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t capnp_read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t capnp_read_u64_le(const uint8_t *p)
{
    return (uint64_t)capnp_read_u32_le(p) | ((uint64_t)capnp_read_u32_le(p + 4) << 32);
}

// --- Cap'n Proto Pointer Inspection & Construction ---

static inline capnp_ptr_type_t capnp_ptr_type(uint64_t ptr)
{
    return (capnp_ptr_type_t)(ptr & 0x3);
}

static inline int32_t capnp_ptr_offset(uint64_t ptr)
{
    return (int32_t)(ptr & 0xfffffffcULL) >> 2;
}

static inline uint16_t capnp_struct_data_words(uint64_t ptr)
{
    return (uint16_t)((ptr >> 32) & 0xffff);
}

static inline uint16_t capnp_struct_ptr_words(uint64_t ptr)
{
    return (uint16_t)((ptr >> 48) & 0xffff);
}

static inline capnp_elem_size_t capnp_list_elem_size(uint64_t ptr)
{
    return (capnp_elem_size_t)((ptr >> 32) & 0x7);
}

static inline uint32_t capnp_list_elem_count(uint64_t ptr)
{
    return (uint32_t)(ptr >> 35);
}

static inline uint64_t capnp_make_struct_ptr(int32_t offset_words, uint16_t data_words, uint16_t ptr_words)
{
    uint64_t p = (uint64_t)CAPNP_PTR_STRUCT;
    p |= ((uint64_t)(offset_words & 0x3fffffff) << 2);
    p |= ((uint64_t)data_words << 32);
    p |= ((uint64_t)ptr_words << 48);
    return p;
}

static inline uint64_t capnp_make_list_ptr(int32_t offset_words, uint8_t elem_size, uint32_t elem_count)
{
    uint64_t p = (uint64_t)CAPNP_PTR_LIST;
    p |= ((uint64_t)(offset_words & 0x3fffffff) << 2);
    p |= ((uint64_t)(elem_size & 0x7) << 32);
    p |= ((uint64_t)(elem_count & 0x1fffffff) << 35);
    return p;
}

static inline uint64_t capnp_make_single_segment_header(uint32_t seg_words)
{
    return (uint64_t)seg_words << 32;
}

// --- Wire Message Parsing & Resolution ---

/**
 * @brief Parse and validate a single-segment Cap'n Proto stream header.
 *
 * @param payload Raw payload buffer.
 * @param payload_len Length of raw payload in bytes.
 * @param[out] out_seg_words Number of words in segment 0.
 * @return esp_err_t ESP_OK if valid, ESP_ERR_INVALID_ARG or ESP_ERR_INVALID_SIZE otherwise.
 */
esp_err_t capnp_parse_single_segment_header(const uint8_t *payload, size_t payload_len, size_t *out_seg_words);

/**
 * @brief Resolve a struct pointer, validate minimum data and pointer word sections,
 * and calculate the base word index for both sections.
 *
 * @param words Pointer to 64-bit word array.
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the struct pointer word.
 * @param min_data_words Minimum required data words.
 * @param min_ptr_words Minimum required pointer words.
 * @param[out] out_data_idx Base index of the struct's data section.
 * @param[out] out_ptr_base Base index of the struct's pointer section (can be NULL).
 * @param[out] out_ptr_words Actual number of pointer words in the struct (can be NULL).
 * @return true if pointer is valid, within bounds, and meets section size constraints; false otherwise.
 */
bool capnp_resolve_struct(const uint64_t *words, size_t total_words, size_t ptr_idx,
                          uint16_t min_data_words, uint16_t min_ptr_words,
                          size_t *out_data_idx, size_t *out_ptr_base, uint16_t *out_ptr_words);

/**
 * @brief Resolve a Data or Text list pointer at words[ptr_idx].
 * Validates element size (1-byte) and byte boundary.
 * In accordance with BIP Appendix B / Cap'n Proto rules, a null pointer (ptr == 0)
 * resolves successfully as empty data (*out_data = NULL, *out_len = 0).
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the pointer word.
 * @param[out] out_data Pointer to start of byte data (or NULL if empty).
 * @param[out] out_len Byte length of the data.
 * @return true if pointer is a valid data/text list pointer or null within bounds, false otherwise.
 */
bool capnp_resolve_data_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                            const uint8_t **out_data, size_t *out_len);

/**
 * @brief Resolve a Data pointer and enforce an exact expected byte count.
 * Returns false if pointer is null, corrupted, or byte length does not match expected_len.
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the pointer word.
 * @param expected_len Exact number of bytes expected (e.g. 32 for hashes/targets).
 * @param[out] out_data Pointer to start of byte data.
 * @return true if pointer is valid, non-null, and len == expected_len; false otherwise.
 */
bool capnp_resolve_data_exact(const uint64_t *words, size_t total_words, size_t ptr_idx,
                              size_t expected_len, const uint8_t **out_data);

/**
 * @brief Resolve a Data pointer and copy bytes into destination buffer.
 * In accordance with Cap'n Proto rules, a null pointer resolves as 0 bytes.
 * Returns false if the wire payload exceeds buf_cap or is corrupted.
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the pointer word.
 * @param[out] out_buf Destination byte buffer.
 * @param buf_cap Capacity of destination buffer in bytes.
 * @param[out] out_len Byte count copied into out_buf.
 * @return true on success; false if out-of-bounds or len > buf_cap.
 */
bool capnp_resolve_data_copy(const uint64_t *words, size_t total_words, size_t ptr_idx,
                             uint8_t *out_buf, size_t buf_cap, size_t *out_len);

/**
 * @brief Resolve a Cap'n Proto Text list pointer directly into a null-terminated C string buffer.
 * Strips the wire trailing null terminator if present and guarantees null-termination.
 * In accordance with Cap'n Proto rules, a null pointer resolves successfully as an empty string.
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the pointer word.
 * @param[out] out_buf Destination character buffer.
 * @param buf_cap Capacity of destination buffer in bytes (including null terminator).
 * @return true if pointer is a valid text list pointer or null within bounds, false otherwise.
 */
bool capnp_resolve_text(const uint64_t *words, size_t total_words, size_t ptr_idx,
                        char *out_buf, size_t buf_cap);

// --- Dynamic List Encoding & Appending ---

/**
 * @brief Append a dynamic Data blob to an encoding buffer at words[*cur_word],
 * set the list pointer at words[ptr_idx], and advance *cur_word.
 *
 * If data is NULL or data_len is 0, writes 0 (Cap'n Proto null pointer) to words[ptr_idx]
 * without advancing *cur_word.
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total capacity of words buffer.
 * @param ptr_idx Index of the pointer word within words.
 * @param[in,out] cur_word In/out pointer to current payload word index.
 * @param data Byte buffer to append.
 * @param data_len Number of bytes to append.
 * @return true on success; false if buffer overflow or invalid arguments.
 */
bool capnp_append_data(uint64_t *words, size_t total_words, size_t ptr_idx,
                       size_t *cur_word, const uint8_t *data, size_t data_len);

/**
 * @brief Append a dynamic Text string to an encoding buffer at words[*cur_word],
 * set the list pointer at words[ptr_idx], and advance *cur_word.
 * In accordance with Cap'n Proto specification, text length includes a trailing null terminator.
 *
 * If str is NULL, writes 0 (Cap'n Proto null pointer) to words[ptr_idx] without advancing *cur_word.
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total capacity of words buffer.
 * @param ptr_idx Index of the pointer word within words.
 * @param[in,out] cur_word In/out pointer to current payload word index.
 * @param str Null-terminated string to append.
 * @return true on success; false if buffer overflow or invalid arguments.
 */
bool capnp_append_text(uint64_t *words, size_t total_words, size_t ptr_idx,
                       size_t *cur_word, const char *str);

// --- Framing & Transport I/O ---

/**
 * @brief Read an exact number of bytes from transport.
 *
 * @param transport ESP transport handle.
 * @param buf Output buffer.
 * @param len Exact length to read.
 * @param timeout_ms Timeout in milliseconds.
 * @return int Total bytes read, or -1 on error/timeout.
 */
int capnp_read_exact(esp_transport_handle_t transport, uint8_t *buf, size_t len, int timeout_ms);

/**
 * @brief Read a single-segment Cap'n Proto frame directly from transport.
 *
 * Reads the 8-byte stream header first and validates segmentCount == 1,
 * seg0_words > 0, and total frame size <= min(CAPNP_MAX_FRAME_SIZE, buf_cap)
 * fail-closed before reading Segment 0 (BIP Section 1.1).
 *
 * Note on framing desync: Stream framing lacks delimiters or magic sync markers.
 * If the stream header is invalid, exceeds CAPNP_MAX_FRAME_SIZE (1 MiB), or a
 * partial read fails mid-frame, framing synchronization is irreversibly lost. In
 * all such cases, this function returns an error and the caller MUST close and
 * drop the underlying transport connection.
 *
 * @param transport ESP transport handle.
 * @param buf Buffer to receive frame payload (must be 8-byte aligned).
 * @param buf_cap Buffer capacity in bytes (must be >= 8).
 * @param timeout_ms Timeout in milliseconds.
 * @param[out] out_len Output byte length of the received frame (including 8-byte header).
 * @return esp_err_t ESP_OK on success, ESP_ERR_TIMEOUT, ESP_ERR_NOT_SUPPORTED,
 *                   ESP_ERR_INVALID_SIZE, or ESP_FAIL.
 */
esp_err_t capnp_read_frame(esp_transport_handle_t transport,
                           uint8_t *buf, size_t buf_cap,
                           int timeout_ms, size_t *out_len);

/**
 * @brief Read a single-segment Cap'n Proto frame, growing an 8-byte-aligned
 * heap buffer on demand up to min(max_frame_size, CAPNP_MAX_FRAME_SIZE).
 *
 * Validates the 8-byte stream header fail-closed before allocating Segment 0.
 * Caller owns *buf and must free() it when done.
 */
esp_err_t capnp_read_frame_dynamic(esp_transport_handle_t transport,
                                   uint8_t **buf, size_t *buf_cap,
                                   size_t max_frame_size,
                                   int timeout_ms, size_t *out_len);

/**
 * @brief Write a single-segment Cap'n Proto frame directly to transport.
 *
 * @param transport ESP transport handle.
 * @param payload Frame payload to send (including 8-byte Cap'n Proto stream header).
 * @param payload_len Length of frame payload in bytes (multiple of 8, >= 8).
 * @return esp_err_t ESP_OK on success, ESP_ERR_INVALID_ARG or ESP_FAIL on failure.
 */
esp_err_t capnp_write_frame(esp_transport_handle_t transport,
                            const uint8_t *payload, size_t payload_len);

#ifdef __cplusplus
}
#endif

#endif /* CAPNP_WIRE_H */
