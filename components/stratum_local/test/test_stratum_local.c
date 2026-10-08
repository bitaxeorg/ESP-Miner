#include "unity.h"
#include "stratum_local_protocol.h"
#include "capnp_wire.h"
#include <string.h>

TEST_CASE("stratum_local encode register request golden vector", "[stratum_local]")
{
    // Canonical RegisterRequest matching BIP Stratum Local test-vectors.md:
    // userIdentity = "axe01"
    // user_agent = "Bitaxe Ultra"
    // nominalHashRate = 500000000000 (uint64, 500 GH/s in H/s: 0x746a528800)
    stratum_local_register_req_t req = {
        .user_identity = "axe01",
        .user_agent = "Bitaxe Ultra",
        .nominal_hash_rate = 500000000000ULL
    };

    static const uint8_t golden_req[80] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 9)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer (data=1, ptr=1, offset=0)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 0 (registerRequest)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00, // Word 3: ptr to RegisterRequest (data=1, ptr=2)
        0x00, 0x88, 0x52, 0x6a, 0x74, 0x00, 0x00, 0x00, // Word 4: 500000000000ULL = 0x746a528800
        0x05, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 5: userIdentity ptr (len=6)
        0x05, 0x00, 0x00, 0x00, 0x6a, 0x00, 0x00, 0x00, // Word 6: userAgent ptr (len=13)
        0x61, 0x78, 0x65, 0x30, 0x31, 0x00, 0x00, 0x00, // Word 7: "axe01\0"
        0x42, 0x69, 0x74, 0x61, 0x78, 0x65, 0x20, 0x55, // Word 8: "Bitaxe U"
        0x6c, 0x74, 0x72, 0x61, 0x00, 0x00, 0x00, 0x00  // Word 9: "ltra\0"
    };

    uint8_t buf[256] __attribute__((aligned(8)));
    size_t len = stratum_local_encode_register_request(&req, buf, sizeof(buf));
    TEST_ASSERT_EQUAL(sizeof(golden_req), len);
    TEST_ASSERT_EQUAL_MEMORY(golden_req, buf, sizeof(golden_req));

    // Check message type
    stratum_local_msg_type_t type = stratum_local_get_msg_type(buf, len);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_REGISTER_REQUEST, type);
}

TEST_CASE("stratum_local decode register response", "[stratum_local]")
{
    // Canonical unpacked Cap'n Proto RegisterResponse frame from BIP test-vectors.md (120 bytes, 15 words)
    // status=ACCEPTED, serverAgent="ready", scriptSigBody={0x01, 0x02, 0x03}, target[30]=1, maxScriptSigLen=100, networkMagic=0xd9b4bef9
    static const uint8_t resp_frame[120] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 14)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 1
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, // Word 3: pointer to RegisterResponse (data=1, ptr=4)
        0x00, 0x00, 0x64, 0x00, 0xf9, 0xbe, 0xb4, 0xd9, // Word 4: status=0, maxScriptSig=100 (0x64), networkMagic=0xd9b4bef9
        0x0d, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 5: serverAgent ptr -> Word 9 (len=6)
        0x0d, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 6: initialTarget ptr -> Word 10 (len=32)
        0x19, 0x00, 0x00, 0x00, 0x1a, 0x00, 0x00, 0x00, // Word 7: scriptSigBody ptr -> Word 14 (len=3)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 8: rejectReason null ptr
        0x72, 0x65, 0x61, 0x64, 0x79, 0x00, 0x00, 0x00, // Word 9: serverAgent "ready\0"
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 10: initialTarget[0..7]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 11: initialTarget[8..15]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 12: initialTarget[16..23]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, // Word 13: initialTarget[24..31] (byte 30 = 1)
        0x01, 0x02, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 14: scriptSigBody {1, 2, 3}
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(resp_frame, sizeof(resp_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_REGISTER_RESPONSE, type);

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_REG_ACCEPTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("ready", resp.server_agent);
    TEST_ASSERT_EQUAL_HEX32(0xd9b4bef9, resp.network_magic);
    TEST_ASSERT_EQUAL(100, resp.max_scriptsig_len);
    TEST_ASSERT_EQUAL(3, resp.scriptsig_body_len);
    TEST_ASSERT_EQUAL_HEX8(0x01, resp.scriptsig_body[0]);
    TEST_ASSERT_EQUAL_HEX8(0x02, resp.scriptsig_body[1]);
    TEST_ASSERT_EQUAL_HEX8(0x03, resp.scriptsig_body[2]);
    TEST_ASSERT_EQUAL_HEX8(0x01, resp.initial_target[30]);
}

TEST_CASE("stratum_local decode register response custom maxScriptSigLen", "[stratum_local]")
{
    // RegisterResponse with maxScriptSigLen = 50 (stored verbatim on wire as 50 = 0x32, no XOR default)
    static uint8_t resp_frame[120] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, // Word 0: Stream Header
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 1
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, // Word 3: pointer to RegisterResponse (data=1, ptr=4)
        0x00, 0x00, 0x32, 0x00, 0xf9, 0xbe, 0xb4, 0xd9, // Word 4: status=0, maxScriptSig=50 (0x32), networkMagic=0xd9b4bef9
        0x0d, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 5: serverAgent ptr -> Word 9 (len=6)
        0x0d, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 6: initialTarget ptr -> Word 10 (len=32)
        0x19, 0x00, 0x00, 0x00, 0x1a, 0x00, 0x00, 0x00, // Word 7: scriptSigBody ptr -> Word 14 (len=3)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 8: rejectReason null ptr
        0x72, 0x65, 0x61, 0x64, 0x79, 0x00, 0x00, 0x00, // Word 9: serverAgent "ready\0"
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 10: initialTarget
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 11
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 12
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, // Word 13
        0x01, 0x02, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 14: scriptSigBody
    };

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(50, resp.max_scriptsig_len);
    TEST_ASSERT_EQUAL_HEX32(0xd9b4bef9, resp.network_magic);
}

TEST_CASE("stratum_local decode mining job raw views", "[stratum_local]")
{
    // Canonical unpacked Cap'n Proto MiningJob frame from BIP Stratum Local test-vectors.md (288 bytes, 36 words)
    static const uint8_t job_frame[288] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 35)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 2 (MiningJob)
        0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x04, 0x00, // Word 3: ptr to MiningJob (data=9, ptr=4)
        0x65, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 4: jobId = 101
        0x00, 0xe0, 0xff, 0x1f, 0xff, 0xff, 0xff, 0xff, // Word 5: versionRollingMask = 0x1fffe000, coinbaseSequence = 0xFFFFFFFF
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, // Word 6: coinbaseLockTime = 0, version = 0x20000000
        0x00, 0xf1, 0x53, 0x65, 0x97, 0x8a, 0x05, 0x17, // Word 7: ntime = 1700000000, nbits = 0x17058a97
        0x40, 0xd1, 0x0c, 0x00, 0x9a, 0x0d, 0x00, 0x00, // Word 8: height = 840000, txCount = 3482
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 9: totalRewardSats = 362500000 sats
        0x80, 0xf0, 0xfa, 0x02, 0x00, 0x00, 0x00, 0x00, // Word 10: feesSats = 50000000 sats
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 11: unallocatedRewardSats = 362500000 sats
        0x40, 0x1f, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, // Word 12: coinbaseWeightBudget = 8000 WU, templateVoutCount = 1
        0x0d, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, // Word 13: scriptSigHead ptr -> Word 17 (len=4)
        0x0d, 0x00, 0x00, 0x00, 0x7a, 0x01, 0x00, 0x00, // Word 14: templateVouts ptr -> Word 18 (len=47)
        0x21, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00, // Word 15: merklePath ptr -> Word 24 (len=64)
        0x3d, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 16: prevHash ptr -> Word 32 (len=32)
        0x03, 0x20, 0xa1, 0x07, 0x00, 0x00, 0x00, 0x00, // Word 17: scriptSigHead (4 bytes)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 18: templateVouts bytes 0..7 (0 sats)
        0x26, 0x6a, 0x24, 0xaa, 0x21, 0xa9, 0xed, 0x00, // Word 19: templateVouts bytes 8..15 (SegWit header)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 20: templateVouts bytes 16..23
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 21: templateVouts bytes 24..31
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 22: templateVouts bytes 32..39
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 23: templateVouts bytes 40..46 (padded)
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 24: merklePath[0] [0..7]
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 25: merklePath[0] [8..15]
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 26: merklePath[0] [16..23]
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 27: merklePath[0] [24..31]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 28: merklePath[1] [0..7]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 29: merklePath[1] [8..15]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 30: merklePath[1] [16..23]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 31: merklePath[1] [24..31]
        0xab, 0x94, 0x84, 0x91, 0x07, 0x12, 0x65, 0xad, // Word 32: prevHash[0..7]
        0x55, 0x23, 0x51, 0xd0, 0xad, 0x62, 0x57, 0x45, // Word 33: prevHash[8..15]
        0x66, 0x8d, 0xa5, 0x4b, 0x01, 0x72, 0x01, 0x00, // Word 34: prevHash[16..23]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 35: prevHash[24..31]
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(job_frame, sizeof(job_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_MINING_JOB, type);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(job_frame, sizeof(job_frame), &job);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_TRUE(job.job_id == 101);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000, job.version_rolling_mask);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, job.coinbase_sequence);
    TEST_ASSERT_EQUAL_UINT32(0, job.coinbase_locktime);
    TEST_ASSERT_EQUAL_HEX32(0x20000000, job.version);
    TEST_ASSERT_EQUAL_UINT32(1700000000, job.ntime);
    TEST_ASSERT_EQUAL_HEX32(0x17058a97, job.nbits);
    TEST_ASSERT_EQUAL_UINT32(840000, job.height);
    TEST_ASSERT_EQUAL_UINT32(3482, job.tx_count);
    TEST_ASSERT_TRUE(job.total_reward_sats == 362500000ULL);
    TEST_ASSERT_TRUE(job.fees_sats == 50000000ULL);
    TEST_ASSERT_TRUE(job.unallocated_reward_sats == 362500000ULL);
    TEST_ASSERT_EQUAL_UINT32(8000, job.coinbase_weight_budget);
    TEST_ASSERT_NOT_NULL(job.prev_hash);
    TEST_ASSERT_EQUAL_HEX8(0xab, job.prev_hash[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, job.prev_hash[31]);
    TEST_ASSERT_EQUAL(4, job.scriptsig_head_len);
    TEST_ASSERT_NOT_NULL(job.scriptsig_head);
    TEST_ASSERT_EQUAL_HEX8(0x03, job.scriptsig_head[0]);
    TEST_ASSERT_EQUAL(2, job.merkle_path_count);
    TEST_ASSERT_NOT_NULL(job.merkle_path);
    TEST_ASSERT_EQUAL_HEX8(0xaa, job.merkle_path[0]);
    TEST_ASSERT_EQUAL_HEX8(0xbb, job.merkle_path[32]);
    TEST_ASSERT_EQUAL_UINT16(1, job.template_vout_count);
    TEST_ASSERT_EQUAL(47, job.template_vouts_len);
    TEST_ASSERT_NOT_NULL(job.template_vouts);
    TEST_ASSERT_EQUAL_HEX8(0x00, job.template_vouts[0]);
    TEST_ASSERT_EQUAL_HEX8(0x26, job.template_vouts[8]);
}

TEST_CASE("stratum_local decode mining job rejects invalid prevHash length", "[stratum_local]")
{
    // Copy canonical job_frame and modify prevHash length
    uint8_t f[288] __attribute__((aligned(8))) = {0};
    f[4] = 0x23; // seg0_words = 35
    f[12] = 0x01; f[14] = 0x01; // Root struct
    f[16] = 0x02; // disc = 2
    f[28] = 0x09; f[30] = 0x04; // MiningJob struct (data=9, ptr=4)
    // Word 16 (offset 128): prevHash ptr (offset=15 -> Word 32, len != 32)
    f[128] = 0x3d; f[132] = 0xfa; f[133] = 0x00;

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects insufficient data words", "[stratum_local]")
{
    // Frame with only 8 data words (< 9) must be rejected in greenfield protocol
    uint8_t f[288] __attribute__((aligned(8))) = {0};
    f[4] = 0x23;
    f[12] = 0x01; f[14] = 0x01;
    f[16] = 0x02;
    f[28] = 0x08; f[30] = 0x04; // data=8 (< 9)

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects non-multiple-of-32 merklePath length", "[stratum_local]")
{
    uint8_t f[288] __attribute__((aligned(8))) = {0};
    f[4] = 0x23;
    f[12] = 0x01; f[14] = 0x01;
    f[16] = 0x02;
    f[28] = 0x09; f[30] = 0x04;
    // Word 15 (offset 120): merklePath ptr with len = 33 (not a multiple of 32)
    f[120] = 0x21; f[124] = 0x0a; f[125] = 0x01;

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects merklePath exceeding max branches", "[stratum_local]")
{
    uint8_t f[288] __attribute__((aligned(8))) = {0};
    f[4] = 0x23;
    f[12] = 0x01; f[14] = 0x01;
    f[16] = 0x02;
    f[28] = 0x09; f[30] = 0x04;
    // Word 15 (offset 120): merklePath ptr with len = 33 * 32 = 1056 bytes (> 32 branches)
    // 1056 = 0x0420 -> encoded as length in Cap'n Proto 1-byte elements: 1056 << 3 = 8448 = 0x2100
    // so byte 124 = 0x00, byte 125 = 0x21
    f[120] = 0x21; f[124] = 0x00; f[125] = 0x21;

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local encode submit share minimal delegated", "[stratum_local]")
{
    // Minimal delegated submit: empty scriptSigTail and empty payouts
    stratum_local_submit_share_t share = {
        .share_id = 1,
        .job_id = 999,
        .nonce = 0x55aa55aa,
        .ntime = 1700000000,
        .version = 0x20000000,
        .scriptsig_tail = NULL,
        .scriptsig_tail_len = 0,
        .miner_vouts = NULL,
        .miner_vouts_len = 0,
        .miner_vout_count = 0
    };

    uint8_t buf[256] __attribute__((aligned(8)));
    size_t len = stratum_local_encode_submit_share(&share, buf, sizeof(buf));
    TEST_ASSERT_GREATER_THAN(0, len);
    TEST_ASSERT_EQUAL(80, len); // 10 words = 80 bytes

    const uint64_t *words = (const uint64_t *)buf;
    // Word 7 (minerVoutCount) must be 0
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)words[7]);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)(words[7] >> 32));
    // Word 8 (scriptSigTail) must be null pointer (0)
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)words[8]);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)(words[8] >> 32));
    // Word 9 (minerVouts) must be null pointer (0)
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)words[9]);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)(words[9] >> 32));

    stratum_local_msg_type_t type = stratum_local_get_msg_type(buf, len);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SUBMIT_SHARE, type);
}

TEST_CASE("stratum_local encode submit share with miner vouts", "[stratum_local]")
{
    uint8_t tail[STRATUM_LOCAL_EXTRANONCE2_LEN] = {0x01, 0x02, 0x03, 0x04};
    uint8_t dummy_txout[34] = {
        0x20, 0x5f, 0xa0, 0x12, 0x00, 0x00, 0x00, 0x00, // 312,500,000 sats
        0x19, 0x76, 0xa9, 0x14,                          // scriptPubKey len + prefix
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x11, 0x11, 0x11, 0x11,
        0x88, 0xac
    };

    stratum_local_submit_share_t share = {
        .share_id = 84,
        .job_id = 101,
        .nonce = 0x12345679,
        .ntime = 1700000010,
        .version = 0x20002000,
        .scriptsig_tail = tail,
        .scriptsig_tail_len = sizeof(tail),
        .miner_vouts = dummy_txout,
        .miner_vouts_len = sizeof(dummy_txout),
        .miner_vout_count = 1
    };

    // Golden wire vector from test-vectors.md (128 bytes, 16 words)
    static const uint8_t golden_submit[128] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, // Word 0: Stream Header (15 words)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 3
        0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x02, 0x00, // Word 3: ptr to SubmitShare (data=4, ptr=2)
        0x54, 0x00, 0x00, 0x00, 0x79, 0x56, 0x34, 0x12, // Word 4: shareId=84, nonce=0x12345679
        0x65, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 5: jobId=101
        0x0a, 0xf1, 0x53, 0x65, 0x00, 0x20, 0x00, 0x20, // Word 6: ntime=1700000010, version=0x20002000
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 7: minerVoutCount=1
        0x05, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, // Word 8: scriptSigTail ptr -> Word 10 (len=4)
        0x05, 0x00, 0x00, 0x00, 0x12, 0x01, 0x00, 0x00, // Word 9: minerVouts ptr -> Word 11 (len=34)
        0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00, // Word 10: scriptSigTail bytes
        0x20, 0x5f, 0xa0, 0x12, 0x00, 0x00, 0x00, 0x00, // Word 11: 312500000 sats
        0x19, 0x76, 0xa9, 0x14, 0x11, 0x11, 0x11, 0x11, // Word 12: scriptPubKey len + prefix
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, // Word 13
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, // Word 14
        0x88, 0xac, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 15
    };

    uint8_t buf[256] __attribute__((aligned(8)));
    size_t len = stratum_local_encode_submit_share(&share, buf, sizeof(buf));
    TEST_ASSERT_EQUAL(sizeof(golden_submit), len);
    TEST_ASSERT_EQUAL_MEMORY(golden_submit, buf, sizeof(golden_submit));
}

TEST_CASE("stratum_local decode share response", "[stratum_local]")
{
    // Canonical ShareResponse frame matching test-vectors.md:
    // shareId=84, jobId=101, status=ACCEPTED, reason="valid", blockFound=false
    static const uint8_t sresp_frame[64] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, // Word 0: Stream Header
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 4
        0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, // Word 3: ptr to ShareResponse
        0x54, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 4: shareId=84, status=0, blockFound=0
        0x65, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 5: jobId=101
        0x01, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 6: ptr to reason "valid"
        0x76, 0x61, 0x6c, 0x69, 0x64, 0x00, 0x00, 0x00  // Word 7: "valid\0"
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(sresp_frame, sizeof(sresp_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SHARE_RESPONSE, type);

    stratum_local_share_resp_t resp;
    esp_err_t err = stratum_local_decode_share_response(sresp_frame, sizeof(sresp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT32(84, resp.share_id);
    TEST_ASSERT_TRUE(resp.job_id == 101);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_SHARE_ACCEPTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("valid", resp.reason);
    TEST_ASSERT_FALSE(resp.block_found);
}

TEST_CASE("stratum_local decode set target", "[stratum_local]")
{
    // Canonical SetTarget frame matching test-vectors.md: target[30]=1 (72 bytes, 9 words)
    static const uint8_t target_frame[72] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, // Word 0: Stream Header
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 5
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, // Word 3: ptr to SetTarget (ptr=1)
        0x01, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 4: Data ptr to target
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 5: target[0..7]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 6: target[8..15]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 7: target[16..23]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00  // Word 8: target[24..31]
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(target_frame, sizeof(target_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SET_TARGET, type);

    stratum_local_set_target_t target;
    esp_err_t err = stratum_local_decode_set_target(target_frame, sizeof(target_frame), &target);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_HEX8(0x01, target.target[30]);
}

TEST_CASE("stratum_local unaligned payload rejection", "[stratum_local]")
{
    uint8_t raw[80] __attribute__((aligned(8))) = {0};
    raw[4] = 0x09; // seg0_words = 9

    // Offset by 1 byte to violate 8-byte alignment
    const uint8_t *unaligned = raw + 1;

    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_UNKNOWN, stratum_local_get_msg_type(unaligned, 70));

    stratum_local_register_resp_t resp;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_local_decode_register_response(unaligned, 70, &resp));

    stratum_local_job_t job;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, stratum_local_decode_job(unaligned, 70, &job));
}

TEST_CASE("stratum_local unsupported discriminant mapping", "[stratum_local]")
{
    // Valid frame structure with future discriminant = 6
    uint64_t words[4] __attribute__((aligned(8))) = {
        capnp_make_single_segment_header(3),
        capnp_make_struct_ptr(0, 1, 1),
        6, // disc = 6 (unsupported)
        0
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type((const uint8_t *)words, sizeof(words));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_UNSUPPORTED, type);
}

TEST_CASE("capnp_wire null pointer resolution", "[stratum_local]")
{
    uint64_t words[2] __attribute__((aligned(8))) = {0, 0};

    // Resolving null Data pointer
    const uint8_t *data = (const uint8_t *)0x1234;
    size_t data_len = 999;
    TEST_ASSERT_TRUE(capnp_resolve_data_ptr(words, 2, 0, &data, &data_len));
    TEST_ASSERT_NULL(data);
    TEST_ASSERT_EQUAL(0, data_len);

    // Resolving null List pointer
    size_t first_elem_idx = 999;
    uint32_t count = 999;
    TEST_ASSERT_TRUE(capnp_resolve_data_list_ptr(words, 2, 1, &first_elem_idx, &count));
    TEST_ASSERT_EQUAL(0, first_elem_idx);
    TEST_ASSERT_EQUAL(0, count);
}
