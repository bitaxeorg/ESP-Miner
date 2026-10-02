#include "script_builder.h"
#include "segwit_addr.h"
#include "libbase58.h"
#include "utils.h"

#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#define OP_0          0x00
#define OP_1          0x51
#define OP_PUSHDATA1  0x4c
#define OP_DUP        0x76
#define OP_EQUAL      0x87
#define OP_EQUALVERIFY 0x88
#define OP_HASH160    0xa9
#define OP_CHECKSIG   0xac
#define OP_RETURN     0x6a

static bool b58_sha256(void *digest, const void *data, size_t datasz)
{
    sha256_bin(data, datasz, digest);
    return true;
}

static void ensure_b58_init(void)
{
    if (b58_sha256_impl == NULL) {
        b58_sha256_impl = b58_sha256;
    }
}

int address_to_scriptpubkey(const char *addr, uint8_t *script, size_t *script_len)
{
    if (!addr || !script || !script_len) {
        return -1;
    }

    size_t addr_len = strlen(addr);
    if (addr_len < 4 || addr_len > 128) {
        return -1;
    }

    // 1. Check for Bech32 / Bech32m addresses (bc1, tb1, bcrt1)
    const char *hrp = NULL;
    if (strncmp(addr, "bcrt1", 5) == 0) {
        hrp = "bcrt";
    } else if (strncmp(addr, "bc1", 3) == 0) {
        hrp = "bc";
    } else if (strncmp(addr, "tb1", 3) == 0) {
        hrp = "tb";
    }

    if (hrp != NULL) {
        int witver = 0;
        uint8_t witprog[40];
        size_t witprog_len = 0;

        if (segwit_addr_decode(&witver, witprog, &witprog_len, hrp, addr) == 1) {
            if (witver == 0 && witprog_len == 20) {
                // P2WPKH: OP_0 PUSH20 <20 bytes>
                script[0] = OP_0;
                script[1] = 0x14;
                memcpy(script + 2, witprog, 20);
                *script_len = 22;
                return 0;
            } else if (witver == 0 && witprog_len == 32) {
                // P2WSH: OP_0 PUSH32 <32 bytes>
                script[0] = OP_0;
                script[1] = 0x20;
                memcpy(script + 2, witprog, 32);
                *script_len = 34;
                return 0;
            } else if (witver == 1 && witprog_len == 32) {
                // P2TR (Taproot): OP_1 PUSH32 <32 bytes>
                script[0] = OP_1;
                script[1] = 0x20;
                memcpy(script + 2, witprog, 32);
                *script_len = 34;
                return 0;
            }
        }
        return -1;
    }

    // 2. Base58Check addresses (Legacy P2PKH: 1/m/n, P2SH: 3/2)
    ensure_b58_init();

    uint8_t decoded[64];
    size_t decoded_len = sizeof(decoded);

    if (!b58tobin(decoded, &decoded_len, addr, 0)) {
        return -1;
    }

    if (decoded_len != 25) {
        return -1;
    }

    uint8_t *data = decoded + (sizeof(decoded) - decoded_len);
    int ver = b58check(data, decoded_len, addr, 0);
    if (ver < 0) {
        return -1;
    }

    uint8_t version = data[0];
    if (version == 0x00 || version == 0x6f) {
        // P2PKH: OP_DUP OP_HASH160 PUSH20 <20 bytes> OP_EQUALVERIFY OP_CHECKSIG
        script[0] = OP_DUP;
        script[1] = OP_HASH160;
        script[2] = 0x14;
        memcpy(script + 3, data + 1, 20);
        script[23] = OP_EQUALVERIFY;
        script[24] = OP_CHECKSIG;
        *script_len = 25;
        return 0;
    } else if (version == 0x05 || version == 0xc4) {
        // P2SH: OP_HASH160 PUSH20 <20 bytes> OP_EQUAL
        script[0] = OP_HASH160;
        script[1] = 0x14;
        memcpy(script + 2, data + 1, 20);
        script[22] = OP_EQUAL;
        *script_len = 23;
        return 0;
    }

    return -1;
}

size_t build_coinbase_output(uint8_t *dest, size_t dest_len, uint64_t sats,
                             const uint8_t *script, size_t script_len)
{
    if (!dest || !script || script_len == 0 || script_len > MAX_SCRIPTPUBKEY_LEN) {
        return 0;
    }

    // Output serialization: [8-byte sats LE] + [1-byte CompactSize len] + [script]
    size_t total_len = 8 + 1 + script_len;
    if (dest_len < total_len) {
        return 0;
    }

    // 8-byte satoshi value (little-endian)
    dest[0] = (uint8_t)(sats);
    dest[1] = (uint8_t)(sats >> 8);
    dest[2] = (uint8_t)(sats >> 16);
    dest[3] = (uint8_t)(sats >> 24);
    dest[4] = (uint8_t)(sats >> 32);
    dest[5] = (uint8_t)(sats >> 40);
    dest[6] = (uint8_t)(sats >> 48);
    dest[7] = (uint8_t)(sats >> 56);

    // CompactSize length (scripts are <= 64 bytes, fits in 1 byte)
    dest[8] = (uint8_t)script_len;

    // scriptPubKey
    memcpy(dest + 9, script, script_len);

    return total_len;
}

size_t build_op_return_output(uint8_t *dest, size_t dest_len,
                              const uint8_t *data, size_t data_len)
{
    if (!dest || (!data && data_len > 0) || data_len > 80) {
        return 0;
    }

    uint8_t script[85];
    size_t script_len = 0;

    script[0] = OP_RETURN;
    if (data_len <= 75) {
        script[1] = (uint8_t)data_len;
        if (data_len > 0) {
            memcpy(script + 2, data, data_len);
        }
        script_len = 2 + data_len;
    } else {
        script[1] = OP_PUSHDATA1;
        script[2] = (uint8_t)data_len;
        memcpy(script + 3, data, data_len);
        script_len = 3 + data_len;
    }

    return build_coinbase_output(dest, dest_len, 0, script, script_len);
}
