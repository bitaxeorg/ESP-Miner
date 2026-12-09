#ifndef BZM_BYTES_H
#define BZM_BYTES_H
#include <stdint.h>

static inline void bzm_store_le32(uint8_t bytes[4], uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) bytes[i] = (uint8_t)(value >> (i * 8));
}

static inline uint32_t bzm_load_le32(const uint8_t bytes[4])
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static inline void bzm_store_be32(uint8_t bytes[4], uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) bytes[3 - i] = (uint8_t)(value >> (i * 8));
}
#endif
