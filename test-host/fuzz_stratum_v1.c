#include "stratum_api.h"
#include "stratum_rx_stream.h"
#include "miner_job.h"
#include "utils.h"

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void cleanup_job_buffers(miner_job_t *job)
{
    free(job->coinbase_prefix);
    free(job->coinbase_suffix);
    job->coinbase_prefix = NULL;
    job->coinbase_suffix = NULL;
    job->coinbase_prefix_len = 0;
    job->coinbase_suffix_len = 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 2) {
        return 0;
    }

    size_t chunk_size = 1 + (data[0] % 64);
    const uint8_t *payload = data + 1;
    size_t payload_len = size - 1;

    // 1. Fuzz direct STRATUM_V1_parse with null-terminated copy
    char *json_copy = (char *)malloc(payload_len + 1);
    if (!json_copy) {
        return 0;
    }
    memcpy(json_copy, payload, payload_len);
    json_copy[payload_len] = '\0';

    // Also fuzz url_decode on the same string (output <= input length)
    char *decoded = (char *)malloc(payload_len + 1);
    if (decoded) {
        url_decode(decoded, json_copy);
        free(decoded);
    }

    StratumApiV1Message msg;
    memset(&msg, 0, sizeof(msg));
    miner_job_t job;
    memset(&job, 0, sizeof(job));
    job.coinbase_prefix = (uint8_t *)malloc(MAX_COINBASE_PREFIX_LEN);
    job.coinbase_suffix = (uint8_t *)malloc(256);

    (void)STRATUM_V1_parse(&msg, json_copy, &job);
    STRATUM_V1_reset_message(&msg);
    cleanup_job_buffers(&job);
    free(json_copy);

    // 2. Fuzz streaming receive + coinb2 extraction via chunked mock transport
    stratum_rx_stream_t stream;
    if (!stratum_rx_stream_init(&stream)) {
        return 0;
    }

    fuzz_transport_ctx_t tctx = {
        .data = payload,
        .len = payload_len,
        .offset = 0,
        .max_chunk = chunk_size,
    };

    memset(&job, 0, sizeof(job));
    job.coinbase_prefix = (uint8_t *)malloc(MAX_COINBASE_PREFIX_LEN);
    job.coinbase_suffix = (uint8_t *)malloc(256);

    for (int i = 0; i < 4; i++) {
        memset(&msg, 0, sizeof(msg));
        int64_t rx_time = 0;
        stratum_v1_rx_status_t st = STRATUM_V1_receive_message(
            (esp_transport_handle_t)(void *)&tctx, &stream, &msg, &job, &rx_time);
        STRATUM_V1_reset_message(&msg);
        if (st == STRATUM_V1_RX_TRANSPORT_ERROR) {
            break;
        }
    }

    cleanup_job_buffers(&job);
    stratum_rx_stream_free(&stream);
    return 0;
}

#ifndef USE_LIBFUZZER
int main(void)
{
    const char *seed = "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100000001000000\",\"ffffffff0100\",[],\"20000000\",\"17034219\",\"65f00000\",true]}\n";
    uint8_t buf[512];
    buf[0] = 13;
    size_t len = strlen(seed);
    memcpy(buf + 1, seed, len);
    LLVMFuzzerTestOneInput(buf, len + 1);
    printf("fuzz_stratum_v1: smoke test completed cleanly (ASan+UBSan)\n");
    return 0;
}
#endif
