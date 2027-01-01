#include "coinbase_decoder.h"

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 4) {
        return 0;
    }

    // 1. Fuzz varint decoding across the raw input
    int offset = 0;
    while (offset >= 0 && (size_t)offset < size) {
        int prev = offset;
        (void)coinbase_decode_varint(data, size, &offset);
        if (offset <= prev) {
            break;
        }
    }

    // 2. Fuzz scriptPubKey -> address decoding (mainnet & testnet)
    char addr_out[MAX_ADDRESS_STRING_LEN];
    size_t spk_len = size > 64 ? 64 : size;
    coinbase_decode_address_from_scriptpubkey(data, spk_len, addr_out, sizeof(addr_out), "bc", false);
    coinbase_decode_address_from_scriptpubkey(data, spk_len, addr_out, sizeof(addr_out), "tb", true);

    // 3. Fuzz user string -> scriptPubKey parsing (null-terminated copy)
    size_t user_len = data[0] % 160;
    if (user_len > size - 4) {
        user_len = size - 4;
    }
    char *user_str = (char *)malloc(user_len + 1);
    if (!user_str) {
        return 0;
    }
    memcpy(user_str, data + 4, user_len);
    user_str[user_len] = '\0';

    uint8_t single_script[MAX_SCRIPTPUBKEY_LEN];
    (void)coinbase_address_to_scriptpubkey(user_str, single_script, sizeof(single_script));

    uint8_t multi_scripts[MAX_USER_ADDRESSES][MAX_SCRIPTPUBKEY_LEN];
    size_t multi_lens[MAX_USER_ADDRESSES];
    (void)coinbase_parse_user_scriptpubkeys(user_str, multi_scripts, multi_lens, MAX_USER_ADDRESSES);

    // 4. Fuzz full coinbase_process_miner_job with split prefix/suffix buffers
    const uint8_t *payload = data + 4 + user_len;
    size_t payload_len = size - 4 - user_len;
    size_t prefix_len = payload_len > 0 ? (data[1] % (payload_len + 1)) : 0;
    if (prefix_len > MAX_COINBASE_PREFIX_LEN) {
        prefix_len = MAX_COINBASE_PREFIX_LEN;
    }
    size_t suffix_len = payload_len - prefix_len;

    // Allocate exact-sized heap buffers so ASan catches 1-byte over-reads
    uint8_t *prefix_buf = prefix_len > 0 ? (uint8_t *)malloc(prefix_len) : NULL;
    uint8_t *suffix_buf = suffix_len > 0 ? (uint8_t *)malloc(suffix_len) : NULL;
    if (prefix_buf) {
        memcpy(prefix_buf, payload, prefix_len);
    }
    if (suffix_buf) {
        memcpy(suffix_buf, payload + prefix_len, suffix_len);
    }

    miner_job_t job;
    memset(&job, 0, sizeof(job));
    static const mining_job_source_t job_types[3] = {
        JOB_TYPE_V1,
        JOB_TYPE_SV2_STANDARD,
        JOB_TYPE_SV2_EXTENDED,
    };
    job.type = job_types[data[2] % 3];
    job.version = 0x20000000U | ((uint32_t)(data[2] & 0x10));
    job.extranonce1_len = data[3] & 0x1F;
    job.extranonce2_len = (data[3] >> 5) & 0x07;
    job.coinbase_prefix = prefix_buf;
    job.coinbase_prefix_len = (uint16_t)prefix_len;
    job.coinbase_suffix = suffix_buf;
    job.coinbase_suffix_len = (uint32_t)suffix_len;

    mining_notification_result_t res;
    (void)coinbase_process_miner_job(&job, user_str, true, &res);
    (void)coinbase_process_miner_job(&job, "bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4", true, &res);

    free(prefix_buf);
    free(suffix_buf);
    free(user_str);
    return 0;
}

#ifndef USE_LIBFUZZER
static uint64_t xorshift64(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

// Structured Bitcoin coinbase seed (realistic v2 segwit coinbase with 2 outputs)
static const uint8_t SEED_COINBASE[] = {
    0x00, 0x30, 0x00, 0x44,
    // prefix: version(4) + vin_count(1) + prevhash(32) + previdx(4) + scriptsig_len(1) + bip34_height(4)
    0x02, 0x00, 0x00, 0x00, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff, 0x10, 0x03, 0x80, 0xd4, 0x0c,
    // suffix: sequence(4) + vout_count(1) + vout0(p2wpkh) + vout1(op_return) + locktime(4)
    0xff, 0xff, 0xff, 0xff, 0x02,
    0x00, 0xf2, 0x05, 0x2a, 0x01, 0x00, 0x00, 0x00,
    0x16, 0x00, 0x14, 0x75, 0x1e, 0x76, 0xe8, 0x19, 0x91, 0x96, 0xd4, 0x54, 0x94,
    0x1c, 0x45, 0xd1, 0xb3, 0xa3, 0x23, 0xf1, 0x43, 0x3b, 0xd6,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x6a, 0x02, 0xaa, 0x21,
    0x00, 0x00, 0x00, 0x00
};

int main(int argc, char **argv)
{
    size_t iterations = 100000;
    if (argc > 1) {
        long n = strtol(argv[1], NULL, 10);
        if (n > 0) {
            iterations = (size_t)n;
        }
    }

    uint64_t rng = 0x123456789ABCDEF0ULL;
    uint8_t buf[512];

    // Run unmutated seed first
    LLVMFuzzerTestOneInput(SEED_COINBASE, sizeof(SEED_COINBASE));

    for (size_t i = 0; i < iterations; i++) {
        size_t len;
        if ((i & 1) == 0) {
            // Mutate structured seed
            len = sizeof(SEED_COINBASE);
            memcpy(buf, SEED_COINBASE, len);
            size_t mutations = 1 + (xorshift64(&rng) % 8);
            for (size_t m = 0; m < mutations; m++) {
                uint64_t r = xorshift64(&rng);
                switch (r & 3) {
                    case 0: buf[r % len] ^= (uint8_t)(1U << ((r >> 8) & 7)); break;
                    case 1: buf[r % len] = (uint8_t)(r >> 8); break;
                    case 2: if (len > 4) len = 4 + (r % (len - 4)); break;
                    case 3:
                        if (len < sizeof(buf)) {
                            buf[len++] = (uint8_t)(r >> 8);
                        }
                        break;
                }
            }
        } else {
            // Pure random bytes
            len = xorshift64(&rng) % sizeof(buf);
            for (size_t j = 0; j < len; j++) {
                buf[j] = (uint8_t)xorshift64(&rng);
            }
        }
        LLVMFuzzerTestOneInput(buf, len);
    }

    printf("fuzz_coinbase_decoder: %zu iterations completed cleanly (ASan+UBSan)\n", iterations);
    return 0;
}
#endif
