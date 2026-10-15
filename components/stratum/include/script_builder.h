#ifndef SCRIPT_BUILDER_H
#define SCRIPT_BUILDER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MAX_SCRIPTPUBKEY_LEN
#define MAX_SCRIPTPUBKEY_LEN 34
#endif
#define MAX_COINBASE_OUTPUT_LEN 96

/**
 * @brief Convert a Bitcoin address string to a scriptPubKey.
 * Supports:
 * - Native SegWit v0 (P2WPKH: bc1q... 20 bytes -> 22 bytes script: 0x00 0x14 <hash>)
 * - Native SegWit v0 (P2WSH: bc1q... 32 bytes -> 34 bytes script: 0x00 0x20 <hash>)
 * - Taproot v1 (P2TR: bc1p... 32 bytes -> 34 bytes script: 0x51 0x20 <pubkey>)
 * - Legacy P2PKH (1... / m... / n... -> 25 bytes script: 0x76 0xa9 0x14 <hash> 0x88 0xac)
 * - Nested SegWit P2SH (3... / 2... -> 23 bytes script: 0xa9 0x14 <hash> 0x87)
 * - Supports mainnet ("bc"), testnet ("tb"), and regtest ("bcrt").
 *
 * @param addr Null-terminated address string.
 * @param script Output buffer for scriptPubKey (must be at least MAX_SCRIPTPUBKEY_LEN bytes).
 * @param script_len Output pointer for length of scriptPubKey.
 * @return 0 on success, -1 on invalid address.
 */
int address_to_scriptpubkey(const char *addr, uint8_t *script, size_t *script_len);

/**
 * @brief Build a consensus-serialized transaction output:
 * [8-byte satoshis LE] [CompactSize script_len] [scriptPubKey bytes]
 *
 * @param dest Output buffer (must be at least 9 + script_len bytes).
 * @param dest_len Total buffer capacity.
 * @param sats Amount in satoshis.
 * @param script scriptPubKey bytes.
 * @param script_len scriptPubKey length.
 * @return Total bytes written, or 0 on error.
 */
size_t build_coinbase_output(uint8_t *dest, size_t dest_len, uint64_t sats,
                             const uint8_t *script, size_t script_len);

/**
 * @brief Build an OP_RETURN data output:
 * [8-byte 0 sats LE] [CompactSize script_len] [OP_RETURN (0x6a)] [push opcode] [data]
 *
 * @param dest Output buffer.
 * @param dest_len Total buffer capacity.
 * @param data Data bytes to embed.
 * @param data_len Length of data (max 80 bytes).
 * @return Total bytes written, or 0 on error.
 */
size_t build_op_return_output(uint8_t *dest, size_t dest_len,
                              const uint8_t *data, size_t data_len);

#ifdef __cplusplus
}
#endif

#endif /* SCRIPT_BUILDER_H */
