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
 * Cap'n Proto Maximum Frame Size for Stratum Local.
 * BIP Appendix B specifies that MiningJob messages MUST NOT exceed 16 KiB (16,384 bytes).
 */
#define CAPNP_MAX_FRAME_SIZE 16384

// Cap'n Proto Pointer Types (bits 0..1 of pointer word)
typedef enum {
    CAPNP_PTR_STRUCT = 0,
    CAPNP_PTR_LIST   = 1,
    CAPNP_PTR_FAR    = 2,
    CAPNP_PTR_OTHER  = 3
} capnp_ptr_type_t;

// Cap'n Proto List Element Sizes (bits 32..34 of list pointer word)
typedef enum {
    CAPNP_ELEM_SIZE_VOID      = 0,
    CAPNP_ELEM_SIZE_1BIT      = 1,
    CAPNP_ELEM_SIZE_1BYTE     = 2, // Data, Text
    CAPNP_ELEM_SIZE_2BYTE     = 3,
    CAPNP_ELEM_SIZE_4BYTE     = 4,
    CAPNP_ELEM_SIZE_8BYTE     = 5,
    CAPNP_ELEM_SIZE_POINTER   = 6, // List of pointers (e.g. List(Data), List(Text))
    CAPNP_ELEM_SIZE_COMPOSITE = 7  // Inline composite (List of structs)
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

static inline void capnp_write_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void capnp_write_u64_le(uint8_t *p, uint64_t v)
{
    capnp_write_u32_le(p, (uint32_t)v);
    capnp_write_u32_le(p + 4, (uint32_t)(v >> 32));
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
 * @brief Resolve a struct pointer at words[ptr_idx].
 * Validates pointer type and boundary within total_words.
 *
 * @param words Pointer to 64-bit word array.
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the pointer word.
 * @param min_needed_words Minimum number of words required after target index (0 to skip).
 * @param[out] out_struct_idx Target index in words array.
 * @return true if pointer is a valid struct pointer within bounds, false otherwise.
 */
bool capnp_resolve_struct_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                             size_t min_needed_words, size_t *out_struct_idx);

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
 * @brief Resolve an inline composite list pointer at words[ptr_idx].
 * Validates element size (composite) and reads the tag word.
 *
 * @param words Pointer to 64-bit word array.
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the pointer word.
 * @param[out] out_tag_idx Index of the tag word in words array.
 * @param[out] out_elem_count Element count from the tag word.
 * @return true if valid composite list pointer, false otherwise.
 */
bool capnp_resolve_composite_list_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                                      size_t *out_tag_idx, uint32_t *out_elem_count);

/**
 * @brief Resolve a List(Data) pointer at words[ptr_idx].
 * Handles both pointer lists (elem_size == 6) and inline composite lists (elem_size == 7).
 * A null pointer (ptr == 0) or count == 0 resolves successfully as an empty list
 * (*out_first_elem_ptr_idx = 0, *out_count = 0).
 *
 * @param words Pointer to 64-bit word array (must be 8-byte aligned).
 * @param total_words Total number of words in the frame.
 * @param ptr_idx Index of the list pointer word.
 * @param[out] out_first_elem_ptr_idx Index of the first Data pointer in words array.
 * @param[out] out_count Number of Data elements in the list.
 * @return true if valid List(Data) pointer or null within bounds, false otherwise.
 */
bool capnp_resolve_data_list_ptr(const uint64_t *words, size_t total_words, size_t ptr_idx,
                                 size_t *out_first_elem_ptr_idx, uint32_t *out_count);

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
 * @brief Read a 4-byte BE length prefixed frame from transport.
 *
 * Note on framing desync: Length-prefixed TCP streaming lacks delimiters or magic sync
 * markers. If a length prefix exceeds CAPNP_MAX_FRAME_SIZE (16 KiB per BIP Appendix B),
 * is 0, or if a partial read fails mid-frame, framing synchronization is irreversibly
 * lost. In all such cases, this function returns an error and the caller MUST close and
 * drop the underlying transport connection.
 *
 * @param transport ESP transport handle.
 * @param buf Buffer to receive frame payload (must be 8-byte aligned).
 * @param buf_cap Buffer capacity in bytes (must be >= 8 and >= CAPNP_MAX_FRAME_SIZE).
 * @param timeout_ms Timeout in milliseconds.
 * @param[out] out_len Output byte length of the received frame.
 * @return esp_err_t ESP_OK on success, ESP_ERR_TIMEOUT, ESP_ERR_INVALID_SIZE, or ESP_FAIL.
 */
esp_err_t capnp_read_frame(esp_transport_handle_t transport,
                           uint8_t *buf, size_t buf_cap,
                           int timeout_ms, size_t *out_len);

/**
 * @brief Write a 4-byte BE length prefixed frame to transport.
 *
 * @param transport ESP transport handle.
 * @param payload Frame payload to send.
 * @param payload_len Length of frame payload.
 * @param timeout_ms Timeout in milliseconds.
 * @return esp_err_t ESP_OK on success, ESP_FAIL on failure.
 */
esp_err_t capnp_write_frame(esp_transport_handle_t transport,
                            const uint8_t *payload, size_t payload_len,
                            int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* CAPNP_WIRE_H */
