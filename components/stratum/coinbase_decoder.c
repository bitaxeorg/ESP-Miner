#include "coinbase_decoder.h"
#include "utils.h"
#include "segwit_addr.h"
#include "libbase58.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <limits.h>

#define BIP110_SIGNAL_BIT 4
#define BIP110_SIGNAL_EXPIRY_BLOCK 965664

// Wrapper for SHA256 to match libbase58's expected signature
static bool my_sha256(void *digest, const void *data, size_t datasz) {
    return sha256_bin(data, datasz, digest);
}

static void ensure_base58_init(void) {
    if (b58_sha256_impl == NULL) {
        b58_sha256_impl = my_sha256;
    }
}

// CashAddr, the Bitcoin Cash address format:
// https://github.com/bitcoincashorg/bitcoincash.org/blob/master/spec/cashaddr.md
#define CASHADDR_CHECKSUM_LEN 8
#define CASHADDR_MAX_PAYLOAD_LEN 61 // P2SH32: 53 characters of data, 8 of checksum

static const char CASHADDR_CHARSET[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
static const char *const CASHADDR_PREFIXES[] = { "bitcoincash", "bchtest", "bchreg" };

static uint64_t cashaddr_polymod_step(uint64_t c, uint8_t value) {
    uint8_t c0 = (uint8_t)(c >> 35);
    c = ((c & 0x07ffffffffULL) << 5) ^ value;
    if (c0 & 0x01) c ^= 0x98f2bc8e61ULL;
    if (c0 & 0x02) c ^= 0x79b76d99e2ULL;
    if (c0 & 0x04) c ^= 0xf33e5fb3c4ULL;
    if (c0 & 0x08) c ^= 0xae2eabe2a8ULL;
    if (c0 & 0x10) c ^= 0x1e4f43e470ULL;
    return c;
}

// Checksum state after the prefix and the ':' separator
static uint64_t cashaddr_polymod_prefix(const char *prefix) {
    uint64_t c = 1;
    for (; *prefix; prefix++) {
        c = cashaddr_polymod_step(c, (uint8_t)(*prefix & 0x1f));
    }
    return cashaddr_polymod_step(c, 0);
}

static bool coinbase_is_cashaddr_prefix(const char *prefix) {
    if (!prefix) return false;
    for (size_t i = 0; i < sizeof(CASHADDR_PREFIXES) / sizeof(CASHADDR_PREFIXES[0]); i++) {
        if (strcmp(prefix, CASHADDR_PREFIXES[i]) == 0) return true;
    }
    return false;
}

// Encode a hash as a CashAddr address with its prefix: type 0 is P2PKH, type 1 is P2SH.
static bool cashaddr_encode(char *output, size_t output_len, const char *prefix,
                            uint8_t type, const uint8_t *hash, size_t hash_len) {
    uint8_t size_bits;
    if (hash_len == 20) {
        size_bits = 0;
    } else if (hash_len == 32) {
        size_bits = 3;
    } else {
        return false;
    }

    // Version byte and hash, as 5-bit values
    uint8_t values[CASHADDR_MAX_PAYLOAD_LEN - CASHADDR_CHECKSUM_LEN];
    size_t count = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i <= hash_len; i++) {
        uint8_t byte = (i == 0) ? (uint8_t)((type << 3) | size_bits) : hash[i - 1];
        acc = ((acc << 8) | byte) & 0xffff;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            values[count++] = (acc >> bits) & 0x1f;
        }
    }
    if (bits > 0) {
        values[count++] = (acc << (5 - bits)) & 0x1f;
    }

    size_t prefix_len = strlen(prefix);
    if (prefix_len + 1 + count + CASHADDR_CHECKSUM_LEN + 1 > output_len) {
        return false;
    }

    uint64_t c = cashaddr_polymod_prefix(prefix);
    for (size_t i = 0; i < count; i++) {
        c = cashaddr_polymod_step(c, values[i]);
    }
    for (int i = 0; i < CASHADDR_CHECKSUM_LEN; i++) {
        c = cashaddr_polymod_step(c, 0);
    }
    c ^= 1;

    char *p = output;
    memcpy(p, prefix, prefix_len);
    p += prefix_len;
    *p++ = ':';
    for (size_t i = 0; i < count; i++) {
        *p++ = CASHADDR_CHARSET[values[i]];
    }
    for (int i = 0; i < CASHADDR_CHECKSUM_LEN; i++) {
        *p++ = CASHADDR_CHARSET[(c >> (5 * (CASHADDR_CHECKSUM_LEN - 1 - i))) & 0x1f];
    }
    *p = '\0';
    return true;
}

// Decode a CashAddr address to its scriptPubKey. The user string is split at ':', so the address
// comes without its prefix: the checksum is tried with each known prefix, and the one that matches
// is returned in prefix_out. Token-aware addresses (types 2 and 3) lock with the same scripts as
// types 0 and 1. Returns the script length, or 0.
static size_t cashaddr_to_scriptpubkey(const char *addr, size_t len, uint8_t *script_out,
                                       size_t max_out, const char **prefix_out) {
    if (len < CASHADDR_CHECKSUM_LEN + 34 || len > CASHADDR_MAX_PAYLOAD_LEN) {
        return 0;
    }

    uint8_t values[CASHADDR_MAX_PAYLOAD_LEN];
    bool lower = false;
    bool upper = false;
    for (size_t i = 0; i < len; i++) {
        char ch = addr[i];
        if (ch >= 'A' && ch <= 'Z') {
            upper = true;
            ch = (char)(ch - 'A' + 'a');
        } else if (ch >= 'a' && ch <= 'z') {
            lower = true;
        }
        const char *pos = (ch != '\0') ? strchr(CASHADDR_CHARSET, ch) : NULL;
        if (!pos) return 0;
        values[i] = (uint8_t)(pos - CASHADDR_CHARSET);
    }
    if (lower && upper) return 0;

    const char *prefix = NULL;
    for (size_t p = 0; p < sizeof(CASHADDR_PREFIXES) / sizeof(CASHADDR_PREFIXES[0]); p++) {
        uint64_t c = cashaddr_polymod_prefix(CASHADDR_PREFIXES[p]);
        for (size_t i = 0; i < len; i++) {
            c = cashaddr_polymod_step(c, values[i]);
        }
        if ((c ^ 1) == 0) {
            prefix = CASHADDR_PREFIXES[p];
            break;
        }
    }
    if (!prefix) return 0;

    // 5-bit values to bytes: version byte, then the hash
    uint8_t data[(CASHADDR_MAX_PAYLOAD_LEN - CASHADDR_CHECKSUM_LEN) * 5 / 8];
    size_t count = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < len - CASHADDR_CHECKSUM_LEN; i++) {
        acc = ((acc << 5) | values[i]) & 0xffff;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            data[count++] = (acc >> bits) & 0xff;
        }
    }
    if (bits >= 5 || (acc & ((1u << bits) - 1)) != 0) return 0;

    uint8_t version = data[0];
    uint8_t type = (version >> 3) & 0x0f;
    size_t hash_len;
    if (version & 0x80) return 0;
    if ((version & 0x07) == 0) {
        hash_len = 20;
    } else if ((version & 0x07) == 3) {
        hash_len = 32;
    } else {
        return 0;
    }
    if (count != 1 + hash_len) return 0;
    const uint8_t *hash = data + 1;

    size_t script_len = 0;
    if ((type == 0 || type == 2) && hash_len == 20 && max_out >= 25) {
        // P2PKH: OP_DUP OP_HASH160 OP_PUSHDATA_20 <20 bytes> OP_EQUALVERIFY OP_CHECKSIG (25 bytes)
        script_out[0] = OP_DUP;
        script_out[1] = OP_HASH160;
        script_out[2] = OP_PUSHDATA_20;
        memcpy(script_out + 3, hash, 20);
        script_out[23] = OP_EQUALVERIFY;
        script_out[24] = OP_CHECKSIG;
        script_len = 25;
    } else if ((type == 1 || type == 3) && hash_len == 20 && max_out >= 23) {
        // P2SH: OP_HASH160 OP_PUSHDATA_20 <20 bytes> OP_EQUAL (23 bytes)
        script_out[0] = OP_HASH160;
        script_out[1] = OP_PUSHDATA_20;
        memcpy(script_out + 2, hash, 20);
        script_out[22] = OP_EQUAL;
        script_len = 23;
    } else if ((type == 1 || type == 3) && hash_len == 32 && max_out >= 35) {
        // P2SH32: OP_HASH256 OP_PUSHDATA_32 <32 bytes> OP_EQUAL (35 bytes)
        script_out[0] = OP_HASH256;
        script_out[1] = OP_PUSHDATA_32;
        memcpy(script_out + 2, hash, 32);
        script_out[34] = OP_EQUAL;
        script_len = 35;
    }

    if (script_len > 0 && prefix_out) {
        *prefix_out = prefix;
    }
    return script_len;
}

uint64_t coinbase_decode_varint(const uint8_t *data, size_t data_len, int *offset) {
    if (!data || !offset || (size_t)*offset >= data_len) {
        return 0;
    }
    uint8_t first_byte = data[*offset];
    (*offset)++;
    
    if (first_byte < 0xFD) {
        return first_byte;
    } else if (first_byte == 0xFD) {
        if ((size_t)*offset + 2 > data_len) {
            *offset = data_len;
            return 0;
        }
        uint64_t value = (uint64_t)data[*offset] | ((uint64_t)data[*offset + 1] << 8);
        *offset += 2;
        return value;
    } else if (first_byte == 0xFE) {
        if ((size_t)*offset + 4 > data_len) {
            *offset = data_len;
            return 0;
        }
        uint64_t value = (uint64_t)data[*offset] | ((uint64_t)data[*offset + 1] << 8) | 
                         ((uint64_t)data[*offset + 2] << 16) | ((uint64_t)data[*offset + 3] << 24);
        *offset += 4;
        return value;
    } else { // 0xFF
        if ((size_t)*offset + 8 > data_len) {
            *offset = data_len;
            return 0;
        }
        uint64_t value = 0;
        for (int i = 0; i < 8; i++) {
            value |= ((uint64_t)data[*offset + i]) << (i * 8);
        }
        *offset += 8;
        return value;
    }
}

void coinbase_decode_address_from_scriptpubkey(const uint8_t *script, size_t script_len, 
                                                char *output, size_t output_len,
                                                const char *bech32_hrp, bool is_testnet) {
    if (script_len == 0 || output_len < 65) {
        snprintf(output, output_len, "unknown");
        return;
    }
    
    ensure_base58_init();
    
    uint8_t p2pkh_version = is_testnet ? 0x6F : 0x00;
    uint8_t p2sh_version  = is_testnet ? 0xC4 : 0x05;

    // Bitcoin Cash: CashAddr addresses, and no witness programs
    bool cashaddr = coinbase_is_cashaddr_prefix(bech32_hrp);

    // P2PKH: OP_DUP OP_HASH160 <20 bytes> OP_EQUALVERIFY OP_CHECKSIG
    if (script_len == 25 && script[0] == OP_DUP && script[1] == OP_HASH160 &&
        script[2] == OP_PUSHDATA_20 && script[23] == OP_EQUALVERIFY && script[24] == OP_CHECKSIG) {
        size_t b58sz = output_len;
        if (cashaddr) {
            if (cashaddr_encode(output, output_len, bech32_hrp, 0, script + 3, 20)) {
                return;
            }
        } else if (b58check_enc(output, &b58sz, p2pkh_version, script + 3, 20)) {
            return;
        }
        // Fallback
        snprintf(output, output_len, "P2PKH:");
        bin2hex(script + 3, 20, output + 6, output_len - 6);
        return;
    }
    
    // P2SH: OP_HASH160 <20 bytes> OP_EQUAL
    if (script_len == 23 && script[0] == OP_HASH160 && script[1] == OP_PUSHDATA_20 && script[22] == OP_EQUAL) {
        size_t b58sz = output_len;
        if (cashaddr) {
            if (cashaddr_encode(output, output_len, bech32_hrp, 1, script + 2, 20)) {
                return;
            }
        } else if (b58check_enc(output, &b58sz, p2sh_version, script + 2, 20)) {
            return;
        }
        // Fallback
        snprintf(output, output_len, "P2SH:");
        bin2hex(script + 2, 20, output + 5, output_len - 5);
        return;
    }

    // P2SH32 (Bitcoin Cash): OP_HASH256 <32 bytes> OP_EQUAL
    if (cashaddr && script_len == 35 && script[0] == OP_HASH256 && script[1] == OP_PUSHDATA_32 &&
        script[34] == OP_EQUAL) {
        if (cashaddr_encode(output, output_len, bech32_hrp, 1, script + 2, 32)) {
            return;
        }
        // Fallback
        snprintf(output, output_len, "P2SH32:");
        bin2hex(script + 2, 32, output + 7, output_len - 7);
        return;
    }

    // P2WPKH: OP_0 <20 bytes>
    if (!cashaddr && script_len == 22 && script[0] == OP_0 && script[1] == OP_PUSHDATA_20) {
        if (segwit_addr_encode(output, bech32_hrp, 0, script + 2, 20)) {
            return;
        }
        // Fallback to hex if encoding fails
        snprintf(output, output_len, "P2WPKH:");
        bin2hex(script + 2, 20, output + 7, output_len - 7);
        return;
    }
    
    // P2WSH: OP_0 <32 bytes>
    if (!cashaddr && script_len == 34 && script[0] == OP_0 && script[1] == OP_PUSHDATA_32) {
        if (segwit_addr_encode(output, bech32_hrp, 0, script + 2, 32)) {
            return;
        }
        // Fallback to hex if encoding fails
        snprintf(output, output_len, "P2WSH:");
        bin2hex(script + 2, 32, output + 6, output_len - 6);
        return;
    }
    
    // P2TR: OP_1 <32 bytes>
    if (!cashaddr && script_len == 34 && script[0] == OP_1 && script[1] == OP_PUSHDATA_32) {
        if (segwit_addr_encode(output, bech32_hrp, 1, script + 2, 32)) {
            return;
        }
        // Fallback to hex if encoding fails
        snprintf(output, output_len, "P2TR:");
        bin2hex(script + 2, 32, output + 5, output_len - 5);
        return;
    }

    // OP_RETURN: OP_RETURN <data>
    if (script_len > 0 && script[0] == OP_RETURN) {
        snprintf(output, output_len, "OP_RETURN: ");
        size_t offset = 1;
        
        // Simple check for small pushdata to skip the length byte
        // If script[1] is the length of the remaining data
        if (script_len > 1 && script[1] > 0 && script[1] <= 0x4b && (size_t)script[1] + 2 == script_len) {
            offset = 2;
        }
        
        size_t out_idx = strlen(output);
        for (size_t i = offset; i < script_len && out_idx < output_len - 1; i++) {
            unsigned char c = script[i];
            output[out_idx++] = isprint(c) ? c : '.';
        }
        output[out_idx] = '\0';
        return;
    }
    
    // Unknown format - just show hex
    snprintf(output, output_len, "UNKNOWN:");
    size_t hex_len = script_len < 32 ? script_len : 32; // Limit to 32 bytes
    bin2hex(script, hex_len, output + 8, output_len - 8);
}

// Store a decoded output, or fold it into the "others" bucket once `outputs[]` is full.
// Pools that pay miners directly from the coinbase can emit far more outputs than the
// array holds, so keep the user's own output and the largest ones and aggregate the rest.
// Zero-value outputs (OP_RETURN / witness commitment) are never evicted; they are dropped
// instead of aggregated because they are not payout recipients.
static void coinbase_store_output(mining_notification_result_t *result, const char *address,
                                  uint64_t value_satoshis, bool is_user_output) {
    int idx = result->output_count;

    if (idx >= MAX_COINBASE_TX_OUTPUTS) {
        if (value_satoshis == 0) return;

        // Pick the smallest non-user output as the eviction candidate.
        uint64_t evict_value = UINT64_MAX;
        idx = -1;
        for (int i = 0; i < MAX_COINBASE_TX_OUTPUTS; i++) {
            if (result->outputs[i].is_user_output) continue;
            if (result->outputs[i].value_satoshis == 0) continue;
            if (result->outputs[i].value_satoshis < evict_value) {
                evict_value = result->outputs[i].value_satoshis;
                idx = i;
            }
        }

        if (idx < 0 || (!is_user_output && value_satoshis <= evict_value)) {
            result->others_count++;
            result->others_value_satoshis += value_satoshis;
            return;
        }

        result->others_count++;
        result->others_value_satoshis += evict_value;
    } else {
        result->output_count++;
    }

    snprintf(result->outputs[idx].address, sizeof(result->outputs[idx].address), "%s", address);
    result->outputs[idx].value_satoshis = value_satoshis;
    result->outputs[idx].is_user_output = is_user_output;
}

#define MIN_ADDRESS_LEN 26
#define MAX_ADDRESS_LEN 90

static const char *coinbase_detect_bech32_hrp(const char *addr) {
    if (!addr) return NULL;
    while (*addr && isspace((unsigned char)*addr)) addr++;
    if (strncasecmp(addr, "bcrt1", 5) == 0) return "bcrt";
    if (strncasecmp(addr, "tb1", 3) == 0)   return "tb";
    if (strncasecmp(addr, "bc1", 3) == 0)   return "bc";
    return NULL;
}

static size_t coinbase_decode_single_address_script(const char *candidate, size_t cand_len,
                                                    uint8_t *script_out, size_t max_out) {
    if (!candidate || cand_len < MIN_ADDRESS_LEN || cand_len > MAX_ADDRESS_LEN ||
        !script_out || max_out < MAX_SCRIPTPUBKEY_LEN) {
        return 0;
    }

    // 1. Check Bech32 / Bech32m (P2WPKH, P2WSH, P2TR)
    const char *hrp = coinbase_detect_bech32_hrp(candidate);
    if (hrp != NULL) {
        int witver = 0;
        uint8_t witprog[40];
        size_t witprog_len = 0;
        if (segwit_addr_decode(&witver, witprog, &witprog_len, hrp, candidate)) {
            if (witver == 0) {
                if (witprog_len == 20) {
                    // P2WPKH: OP_0 OP_PUSHDATA_20 <20 bytes> (22 bytes)
                    if (max_out < 22) return 0;
                    script_out[0] = OP_0;
                    script_out[1] = OP_PUSHDATA_20;
                    memcpy(script_out + 2, witprog, 20);
                    return 22;
                } else if (witprog_len == 32) {
                    // P2WSH: OP_0 OP_PUSHDATA_32 <32 bytes> (34 bytes)
                    if (max_out < 34) return 0;
                    script_out[0] = OP_0;
                    script_out[1] = OP_PUSHDATA_32;
                    memcpy(script_out + 2, witprog, 32);
                    return 34;
                }
            } else if (witver == 1) {
                if (witprog_len == 32) {
                    // P2TR: OP_1 OP_PUSHDATA_32 <32 bytes> (34 bytes)
                    if (max_out < 34) return 0;
                    script_out[0] = OP_1;
                    script_out[1] = OP_PUSHDATA_32;
                    memcpy(script_out + 2, witprog, 32);
                    return 34;
                }
            } else if (witver >= 2 && witver <= 16) {
                if (max_out < 2 + witprog_len) return 0;
                script_out[0] = (uint8_t)(0x50 + witver);
                script_out[1] = (uint8_t)witprog_len;
                memcpy(script_out + 2, witprog, witprog_len);
                return 2 + witprog_len;
            }
        }
    }

    // 2. Check Base58Check (P2PKH, P2SH)
    ensure_base58_init();
    uint8_t b58bin[25];
    size_t binsz = sizeof(b58bin);
    if (b58tobin(b58bin, &binsz, candidate, cand_len)) {
        if (binsz == 25 && b58check(b58bin, 25, candidate, cand_len) >= 0) {
            uint8_t ver = b58bin[0];
            if (ver == 0x00 || ver == 0x6F) {
                // P2PKH: OP_DUP OP_HASH160 OP_PUSHDATA_20 <20 bytes> OP_EQUALVERIFY OP_CHECKSIG (25 bytes)
                if (max_out < 25) return 0;
                script_out[0] = OP_DUP;
                script_out[1] = OP_HASH160;
                script_out[2] = OP_PUSHDATA_20;
                memcpy(script_out + 3, b58bin + 1, 20);
                script_out[23] = OP_EQUALVERIFY;
                script_out[24] = OP_CHECKSIG;
                return 25;
            } else if (ver == 0x05 || ver == 0xC4) {
                // P2SH: OP_HASH160 OP_PUSHDATA_20 <20 bytes> OP_EQUAL (23 bytes)
                if (max_out < 23) return 0;
                script_out[0] = OP_HASH160;
                script_out[1] = OP_PUSHDATA_20;
                memcpy(script_out + 2, b58bin + 1, 20);
                script_out[22] = OP_EQUAL;
                return 23;
            }
        }
    }

    // 3. Check CashAddr (Bitcoin Cash: P2PKH, P2SH, P2SH32)
    size_t cashaddr_len = cashaddr_to_scriptpubkey(candidate, cand_len, script_out, max_out, NULL);
    if (cashaddr_len > 0) {
        return cashaddr_len;
    }

    // 4. Check Direct Raw Hex scriptPubKey (e.g. 0014..., 5120..., 76a914...)
    if (cand_len >= 44 && cand_len <= 80 && (cand_len % 2 == 0)) {
        bool all_hex = true;
        for (size_t i = 0; i < cand_len; i++) {
            if (!isxdigit((unsigned char)candidate[i])) {
                all_hex = false;
                break;
            }
        }
        if (all_hex) {
            size_t raw_len = cand_len / 2;
            if (max_out >= raw_len) {
                hex2bin(candidate, script_out, raw_len);
                return raw_len;
            }
        }
    }

    return 0;
}

static void coinbase_detect_network(const char *user, const char **bech32_hrp, bool *is_testnet) {
    const char *detected_hrp = "bc";
    bool detected_testnet = false;

    if (user) {
        const char *p = user;
        while (*p) {
            while (*p && !isalnum((unsigned char)*p)) {
                p++;
            }
            if (!*p) break;

            const char *start = p;
            while (*p && isalnum((unsigned char)*p)) {
                p++;
            }
            size_t seg_len = p - start;

            if (seg_len >= MIN_ADDRESS_LEN && seg_len <= MAX_ADDRESS_LEN) {
                char candidate[MAX_ADDRESS_LEN + 1];
                memcpy(candidate, start, seg_len);
                candidate[seg_len] = '\0';

                const char *hrp = coinbase_detect_bech32_hrp(candidate);
                if (hrp) {
                    detected_hrp = hrp;
                    detected_testnet = (strcmp(hrp, "bc") != 0);
                    break;
                }

                // Check Base58Check
                ensure_base58_init();
                uint8_t b58bin[25];
                size_t binsz = sizeof(b58bin);
                if (b58tobin(b58bin, &binsz, candidate, seg_len)) {
                    if (binsz == 25 && b58check(b58bin, 25, candidate, seg_len) >= 0) {
                        uint8_t ver = b58bin[0];
                        if (ver == 0x6F || ver == 0xC4) {
                            detected_hrp = "tb";
                            detected_testnet = true;
                            break;
                        } else if (ver == 0x00 || ver == 0x05) {
                            detected_hrp = "bc";
                            detected_testnet = false;
                            break;
                        }
                    }
                }

                // Check CashAddr: outputs are then shown as CashAddr addresses
                uint8_t script[MAX_SCRIPTPUBKEY_LEN];
                const char *cashaddr_prefix = NULL;
                if (cashaddr_to_scriptpubkey(candidate, seg_len, script, sizeof(script), &cashaddr_prefix) > 0) {
                    detected_hrp = cashaddr_prefix;
                    detected_testnet = (strcmp(cashaddr_prefix, "bitcoincash") != 0);
                    break;
                }
            }
        }
    }

    if (bech32_hrp) *bech32_hrp = detected_hrp;
    if (is_testnet) *is_testnet = detected_testnet;
}

int coinbase_parse_user_scriptpubkeys(const char *user,
                                      uint8_t scripts_out[][MAX_SCRIPTPUBKEY_LEN],
                                      size_t script_lens[],
                                      int max_scripts) {
    if (!user || !scripts_out || !script_lens || max_scripts <= 0) {
        return 0;
    }

    int count = 0;
    const char *p = user;

    while (*p && count < max_scripts) {
        // Skip anything that can't be in an address (non-alphanumeric)
        while (*p && !isalnum((unsigned char)*p)) {
            p++;
        }
        if (!*p) break;

        const char *start = p;
        while (*p && isalnum((unsigned char)*p)) {
            p++;
        }
        size_t seg_len = p - start;

        // Fast length check: only attempt decoding if segment length matches valid Bitcoin addresses
        if (seg_len >= MIN_ADDRESS_LEN && seg_len <= MAX_ADDRESS_LEN) {
            char candidate[MAX_ADDRESS_LEN + 1];
            memcpy(candidate, start, seg_len);
            candidate[seg_len] = '\0';

            uint8_t script_buf[MAX_SCRIPTPUBKEY_LEN];
            size_t slen = coinbase_decode_single_address_script(candidate, seg_len,
                                                                script_buf,
                                                                sizeof(script_buf));
            if (slen > 0) {
                // Avoid storing duplicate scriptPubKeys
                bool dup = false;
                for (int i = 0; i < count; i++) {
                    if (script_lens[i] == slen && memcmp(scripts_out[i], script_buf, slen) == 0) {
                        dup = true;
                        break;
                    }
                }
                if (!dup) {
                    memcpy(scripts_out[count], script_buf, slen);
                    script_lens[count] = slen;
                    count++;
                }
            }
        }
    }

    return count;
}

size_t coinbase_address_to_scriptpubkey(const char *user, uint8_t *script_out, size_t max_out) {
    if (!user || !script_out || max_out < MAX_SCRIPTPUBKEY_LEN) {
        return 0;
    }

    uint8_t scripts[1][MAX_SCRIPTPUBKEY_LEN];
    size_t lens[1];
    int count = coinbase_parse_user_scriptpubkeys(user, scripts, lens, 1);
    if (count > 0) {
        if (max_out < lens[0]) {
            return 0;
        }
        memcpy(script_out, scripts[0], lens[0]);
        return lens[0];
    }

    return 0;
}

static esp_err_t parse_coinbase_suffix(const miner_job_t *job,
                                       int offset,
                                       const uint8_t user_scripts[MAX_USER_ADDRESSES][MAX_SCRIPTPUBKEY_LEN],
                                       const size_t user_script_lens[MAX_USER_ADDRESSES],
                                       int user_script_count,
                                       const char *bech32_hrp,
                                       bool is_testnet,
                                       bool decode_coinbase_tx,
                                       mining_notification_result_t *result)
{
    int coinbase_2_len = job->coinbase_suffix_len;
    const uint8_t *coinbase_2_bin = job->coinbase_suffix;

    // Read sequence (4 bytes) for BIP-54 detection
    if (offset + 4 > coinbase_2_len) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t nSequence = 0;
    for (int i = 0; i < 4; i++) {
        nSequence |= ((uint32_t)coinbase_2_bin[offset + i]) << (i * 8);
    }
    offset += 4;

    // Decode output count
    if (offset >= coinbase_2_len) {
        return ESP_ERR_INVALID_ARG;
    }

    uint64_t num_outputs = coinbase_decode_varint(coinbase_2_bin, coinbase_2_len, &offset);
    if (num_outputs == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    result->output_count = 0;
    result->total_output_count = (num_outputs > (uint64_t)INT_MAX) ? INT_MAX : (int)num_outputs;

    // Parse each output
    for (uint64_t i = 0; i < num_outputs; i++) {
        // Read value (8 bytes, little-endian)
        if (offset > coinbase_2_len || coinbase_2_len - offset < 8) {
            return ESP_ERR_INVALID_ARG;
        }

        uint64_t value_satoshis = 0;
        for (int j = 0; j < 8; j++) {
            value_satoshis |= ((uint64_t)coinbase_2_bin[offset + j]) << (j * 8);
        }
        offset += 8;

        // Add to total value with overflow protection
        if (UINT64_MAX - result->total_value_satoshis < value_satoshis) {
            return ESP_ERR_INVALID_ARG;
        }
        result->total_value_satoshis += value_satoshis;

        // Read scriptPubKey length
        if (offset >= coinbase_2_len) {
            return ESP_ERR_INVALID_ARG;
        }
        uint64_t script_len = coinbase_decode_varint(coinbase_2_bin, coinbase_2_len, &offset);

        if (offset > coinbase_2_len || script_len > (size_t)(coinbase_2_len - offset)) {
            return ESP_ERR_INVALID_ARG;
        }

        if (decode_coinbase_tx) {
            const uint8_t *script_ptr = coinbase_2_bin + offset;

            // Constant-time binary scriptPubKey matching
            bool is_user_output = false;
            if (user_script_count > 0 && value_satoshis > 0) {
                for (int u = 0; u < user_script_count; u++) {
                    if (script_len == user_script_lens[u] &&
                        memcmp(script_ptr, user_scripts[u], script_len) == 0) {
                        is_user_output = true;
                        break;
                    }
                }
            }

            if (is_user_output) {
                result->user_value_satoshis += value_satoshis;
            }

            char output_address[MAX_ADDRESS_STRING_LEN];
            coinbase_decode_address_from_scriptpubkey(script_ptr, script_len, output_address, MAX_ADDRESS_STRING_LEN, bech32_hrp, is_testnet);

            coinbase_store_output(result, output_address, value_satoshis, is_user_output);
        }

        offset += script_len;
    }

    // Read nLockTime (exact 4 bytes at the end of the transaction)
    if (offset > coinbase_2_len || coinbase_2_len - offset != 4U) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t nLockTime = 0;
    for (int i = 0; i < 4; i++) {
        nLockTime |= ((uint32_t)coinbase_2_bin[offset + i]) << (i * 8);
    }

    // Detect BIP-54 signaling: nLockTime = block_height - 1 AND nSequence != 0xffffffff
    result->bip54_signaling = decode_coinbase_tx && (result->block_height > 0) &&
                              (nLockTime == result->block_height - 1) && (nSequence != 0xffffffff);

    // Partition outputs so that verified user outputs appear first
    for (int i = 1; i < result->output_count; i++) {
        if (result->outputs[i].is_user_output) {
            coinbase_output_t temp = result->outputs[i];
            int j = i;
            while (j > 0 && !result->outputs[j - 1].is_user_output) {
                result->outputs[j] = result->outputs[j - 1];
                j--;
            }
            result->outputs[j] = temp;
        }
    }

    return ESP_OK;
}

const char *coinbase_payout_status_to_string(coinbase_payout_status_t status) {
    switch (status) {
        case COINBASE_PAYOUT_VERIFIED:
            return "verified";
        case COINBASE_PAYOUT_NOT_FOUND:
            return "not_found";
        case COINBASE_PAYOUT_NOT_APPLICABLE:
            return "not_applicable";
        case COINBASE_PAYOUT_UNKNOWN:
        default:
            return "unknown";
    }
}

esp_err_t coinbase_process_miner_job(const miner_job_t *job,
                                     const char *user_address,
                                     bool decode_coinbase_tx,
                                     mining_notification_result_t *result) {
    if (!job || !result || !job->coinbase_prefix || !job->coinbase_suffix) return ESP_ERR_INVALID_ARG;

    // Initialize result
    result->total_value_satoshis = 0;
    result->user_value_satoshis = 0;
    result->total_output_count = 0;
    result->others_count = 0;
    result->others_value_satoshis = 0;
    result->payout_status = COINBASE_PAYOUT_UNKNOWN;
    result->decode_coinbase_tx = decode_coinbase_tx;

    const char *bech32_hrp = "bc";
    bool is_testnet = false;
    uint8_t user_scripts[MAX_USER_ADDRESSES][MAX_SCRIPTPUBKEY_LEN];
    size_t user_script_lens[MAX_USER_ADDRESSES];
    int user_script_count = 0;

    if (decode_coinbase_tx && user_address) {
        user_script_count = coinbase_parse_user_scriptpubkeys(user_address,
                                                              user_scripts,
                                                              user_script_lens,
                                                              MAX_USER_ADDRESSES);
        coinbase_detect_network(user_address, &bech32_hrp, &is_testnet);
    }

    // Parse Coinbase prefix for ScriptSig info
    int coinbase_1_len = job->coinbase_prefix_len;
    int coinbase_1_offset = 41; // Skip version (4), inputcount (1), prevhash (32), vout (4)
    
    if (coinbase_1_len < coinbase_1_offset + 1) return ESP_ERR_INVALID_ARG;

    uint64_t scriptsig_len = coinbase_decode_varint(job->coinbase_prefix, coinbase_1_len, &coinbase_1_offset);

    if (scriptsig_len == 0 || scriptsig_len > INT_MAX || coinbase_1_len < coinbase_1_offset + 1) return ESP_ERR_INVALID_ARG;
    
    uint8_t block_height_len = job->coinbase_prefix[coinbase_1_offset++];

    if (block_height_len == 0 || block_height_len > 4 || coinbase_1_len < coinbase_1_offset + block_height_len) return ESP_ERR_INVALID_ARG;

    result->block_height = 0;
    memcpy(&result->block_height, job->coinbase_prefix + coinbase_1_offset, block_height_len);
    coinbase_1_offset += block_height_len;

    // Detect BIP-110 signaling: check if bit 4 (0x00000010) is set in version
    result->bip110_signaling = decode_coinbase_tx && result->block_height < BIP110_SIGNAL_EXPIRY_BLOCK && (job->version & (1U << BIP110_SIGNAL_BIT)) != 0;

    // Calculate remaining scriptsig length (excluding block height part)
    int scriptsig_length = (int)scriptsig_len - 1 - block_height_len;
    size_t extranonce1_len = job->extranonce1_len;
    size_t extranonce2_len = job->extranonce2_len;
    
    // Check if scriptsig extends into coinbase_suffix (meaning it covers the extranonces)
    if (coinbase_1_len - coinbase_1_offset < scriptsig_length) {
        scriptsig_length -= (extranonce1_len + extranonce2_len);
    }
    
    result->scriptsig[0] = '\0';

    // Extract miner tag if present
    if (scriptsig_length > 0) {
        if (scriptsig_length >= (int)sizeof(result->scriptsig)) {
            scriptsig_length = (int)sizeof(result->scriptsig) - 1;
        }

        int coinbase_1_tag_len = coinbase_1_len - coinbase_1_offset;
        if (coinbase_1_tag_len > scriptsig_length) {
            coinbase_1_tag_len = scriptsig_length;
        }

        if (coinbase_1_tag_len > 0) {
            memcpy(result->scriptsig, job->coinbase_prefix + coinbase_1_offset, coinbase_1_tag_len);
        }

        int coinbase_2_tag_len = scriptsig_length - coinbase_1_tag_len;
        int coinbase_2_len = job->coinbase_suffix_len;

        if (coinbase_2_len >= coinbase_2_tag_len) {
            if (coinbase_2_tag_len > 0) {
                memcpy(result->scriptsig + coinbase_1_tag_len, job->coinbase_suffix, coinbase_2_tag_len);
            }

            // Filter non-printable characters
            for (int i = 0; i < scriptsig_length; i++) {
                if (!isprint((unsigned char)result->scriptsig[i])) {
                    result->scriptsig[i] = '.';
                }
            }
            result->scriptsig[scriptsig_length] = '\0';
        } else {
            result->scriptsig[0] = '\0';
        }
    }

    // 3. Calculate offset in coinbase_2 where scriptSig ends and nSequence/outputs begin
    int raw_scriptsig_remainder = ((int)scriptsig_len - 1 - block_height_len) - (coinbase_1_len - coinbase_1_offset);
    int coinbase_2_offset = 0;
    if (raw_scriptsig_remainder > 0) {
        int remainder_in_coinbase_2 = raw_scriptsig_remainder - (extranonce1_len + extranonce2_len);
        if (remainder_in_coinbase_2 > 0) {
            coinbase_2_offset = remainder_in_coinbase_2;
        }
    }

    // 4. Parse Coinbase Suffix (nSequence, outputs, nLockTime)
    esp_err_t err = parse_coinbase_suffix(job, coinbase_2_offset,
                                          (const uint8_t (*)[MAX_SCRIPTPUBKEY_LEN])user_scripts,
                                          user_script_lens,
                                          user_script_count,
                                          bech32_hrp,
                                          is_testnet,
                                          decode_coinbase_tx,
                                          result);
    if (err != ESP_OK) {
        result->scriptsig[0] = '\0';
        result->payout_status = COINBASE_PAYOUT_UNKNOWN;
        return err;
    }

    if (!decode_coinbase_tx) {
        result->payout_status = COINBASE_PAYOUT_UNKNOWN;
    } else if (user_script_count == 0) {
        result->payout_status = COINBASE_PAYOUT_NOT_APPLICABLE;
    } else if (result->user_value_satoshis > 0) {
        result->payout_status = COINBASE_PAYOUT_VERIFIED;
    } else {
        result->payout_status = COINBASE_PAYOUT_NOT_FOUND;
    }

    return ESP_OK;
}
