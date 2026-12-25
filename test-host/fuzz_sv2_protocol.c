#include "sv2_protocol.h"
#include "miner_job.h"

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) {
        return 0;
    }

    // 1. Frame header parsing
    if (size >= SV2_FRAME_HEADER_SIZE) {
        sv2_frame_header_t hdr;
        (void)sv2_parse_frame_header(data, &hdr);
    }

    // Allocate exact-sized payload buffer so ASan catches 1-byte over-reads
    uint32_t plen = (uint32_t)size;
    uint8_t *payload = (uint8_t *)malloc(size);
    if (!payload) {
        return 0;
    }
    memcpy(payload, data, size);

    // 2. Fuzz all SV2 message parsers
    uint16_t used_ver = 0;
    uint32_t flags = 0;
    (void)sv2_parse_setup_connection_success(payload, plen, &used_ver, &flags);

    uint32_t req_id = 0, ch_id = 0, group_ch_id = 0;
    uint8_t target[32];
    uint8_t en_prefix[SV2_MAX_EXTRANONCE_SIZE];
    uint8_t en_prefix_len = 0;
    (void)sv2_parse_open_channel_success(payload, plen, &req_id, &ch_id, target,
                                         en_prefix, &en_prefix_len, &group_ch_id);

    uint16_t en_size = 0;
    (void)sv2_parse_open_extended_channel_success(payload, plen, &req_id, &ch_id, target,
                                                  &en_size, en_prefix, &en_prefix_len, &group_ch_id);

    uint32_t job_id = 0, min_ntime = 0, version = 0;
    bool has_min_ntime = false;
    uint8_t merkle_root[32];
    (void)sv2_parse_new_mining_job(payload, plen, &ch_id, &job_id,
                                   &has_min_ntime, &min_ntime, &version, merkle_root);

    uint8_t prev_hash[32];
    uint32_t nbits = 0;
    (void)sv2_parse_set_new_prev_hash(payload, plen, &ch_id, &job_id, prev_hash, &min_ntime, &nbits);

    (void)sv2_parse_set_extranonce_prefix(payload, plen, &ch_id, en_prefix, &en_prefix_len);
    (void)sv2_parse_set_target(payload, plen, &ch_id, target);

    uint32_t last_seq = 0, accepted = 0, seq_num = 0;
    (void)sv2_parse_submit_shares_success(payload, plen, &ch_id, &last_seq, &accepted);

    char err_code[64];
    (void)sv2_parse_submit_shares_error(payload, plen, &ch_id, &seq_num, err_code, sizeof(err_code));

    miner_job_t job;
    memset(&job, 0, sizeof(job));
    job.coinbase_prefix = (uint8_t *)malloc(MAX_COINBASE_PREFIX_LEN);
    job.coinbase_suffix = (uint8_t *)malloc(256);
    bool vr_allowed = false;
    (void)sv2_parse_new_extended_mining_job(payload, plen, &ch_id, &job, &has_min_ntime, &vr_allowed);

    free(job.coinbase_prefix);
    free(job.coinbase_suffix);
    free(payload);
    return 0;
}

#ifndef USE_LIBFUZZER
int main(void)
{
    uint8_t seed[64] = {0};
    LLVMFuzzerTestOneInput(seed, sizeof(seed));
    printf("fuzz_sv2_protocol: smoke test completed cleanly (ASan+UBSan)\n");
    return 0;
}
#endif
