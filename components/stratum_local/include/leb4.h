#ifndef LEB4_H
#define LEB4_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- Compact LEB4 Search-Space Partitioning for Leaf Miners (BIP §4.2) ---

/**
 * @brief Returns the number of prefix bits consumed by a 32-bit LEB4 prefix:
 * bits(P) = (P == 0) ? 0 : (32 - (ctz(P) / 4) * 4).
 */
static inline uint8_t leb4_bits(uint32_t p)
{
    return p ? (uint8_t)(32 - (__builtin_ctz(p) & ~3)) : 0;
}

/**
 * @brief Returns the remaining rollable LSB bit budget for a LEB4 prefix P:
 * budget(P) = 32 - leb4_bits(p).
 */
static inline uint8_t leb4_budget(uint32_t p)
{
    return (uint8_t)(32 - leb4_bits(p));
}

/**
 * @brief Validates that a 32-bit value is a well-formed LEB4 path prefix (0 or more hops).
 */
static inline bool leb4_is_valid_path(uint32_t p)
{
    if (p == 0) return true;
    if ((p & 0xF0000000U) == 0) return false;
    uint32_t s = p >> (__builtin_ctz(p) & ~3);
    if ((s & 0xF) < 1 || (s & 0xF) > 7) return false;
    for (; s; s >>= 4) {
        if ((s & 0xF) == 0) return false;
    }
    return true;
}

/**
 * @brief Validates that a 32-bit value is a single well-formed LEB4 hop prefix.
 */
static inline bool leb4_is_valid_hop(uint32_t p)
{
    if (p == 0 || (p & 0xF0000000U) == 0) return false;
    uint32_t s = p >> (__builtin_ctz(p) & ~3);
    if ((s & 0xF) < 1 || (s & 0xF) > 7) return false;
    for (s >>= 4; s; s >>= 4) {
        if ((s & 0xF) < 8) return false;
    }
    return true;
}

/**
 * @brief Associative LEB4 prefix composition: Combine(outer, inner) = outer | (inner >> bits(outer)).
 */
static inline bool leb4_combine(uint32_t outer, uint32_t inner, uint32_t *out_combined)
{
    if (!out_combined || !leb4_is_valid_path(outer) || !leb4_is_valid_path(inner)) return false;
    uint8_t b_outer = leb4_bits(outer);
    uint8_t b_inner = leb4_bits(inner);
    if ((uint16_t)b_outer + (uint16_t)b_inner > 32) return false;
    *out_combined = outer | (b_outer >= 32 ? 0 : (inner >> b_outer));
    return true;
}

/**
 * @brief Constructs a 32-bit workerNonce from an effective LEB4 prefix and a rolling counter.
 */
static inline uint32_t leb4_make_worker_nonce(uint32_t effective_prefix, uint32_t counter)
{
    uint8_t budget = leb4_budget(effective_prefix);
    uint32_t mask = (budget >= 32) ? 0xFFFFFFFFU : ((1U << budget) - 1U);
    return effective_prefix | (counter & mask);
}

/**
 * @brief Verifies whether a submitted workerNonce conforms to the effective LEB4 prefix.
 */
static inline bool leb4_is_valid_worker_nonce(uint32_t worker_nonce, uint32_t effective_prefix)
{
    if (!leb4_is_valid_path(effective_prefix)) return false;
    uint8_t budget = leb4_budget(effective_prefix);
    uint32_t mask = (budget >= 32) ? 0xFFFFFFFFU : ((1U << budget) - 1U);
    return (worker_nonce & ~mask) == (effective_prefix & ~mask);
}

#ifdef __cplusplus
}
#endif

#endif /* LEB4_H */
