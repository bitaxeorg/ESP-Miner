#include "unity.h"
#include "stratum_local_protocol.h"
#include "capnp_wire.h"
#include "leb4.h"
#include "mining.h"
#include "utils.h"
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
    // Canonical unpacked Cap'n Proto RegisterResponse frame with single-hop LEB4 workerPrefix = 0x10000000
    // status=ACCEPTED (0), networkMagic=0xd9b4bef9, workerPrefix=0x10000000 (Tier 0 slot 0, budget=28), serverAgent="ready"
    static const uint8_t resp_frame[72] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 8)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 1 (registerResponse)
        0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, // Word 3: ptr to RegisterResponse (data=2, ptr=2)
        0x00, 0x00, 0x00, 0x00, 0xf9, 0xbe, 0xb4, 0xd9, // Word 4: status=0, padding=0, networkMagic=0xd9b4bef9
        0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, // Word 5: workerPrefix = 0x10000000 (LE)
        0x05, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 6: serverAgent ptr -> Word 8 (len=6)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 7: rejectReason null ptr
        0x72, 0x65, 0x61, 0x64, 0x79, 0x00, 0x00, 0x00  // Word 8: serverAgent "ready\0"
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(resp_frame, sizeof(resp_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_REGISTER_RESPONSE, type);

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_REG_ACCEPTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("ready", resp.server_agent);
    TEST_ASSERT_EQUAL_HEX32(0xd9b4bef9, resp.network_magic);
    TEST_ASSERT_EQUAL_HEX32(0x10000000, resp.worker_prefix);
    TEST_ASSERT_EQUAL_UINT8(28, resp.nonce_budget);
}

TEST_CASE("stratum_local decode register response zero budget solo", "[stratum_local]")
{
    // RegisterResponse with valid Tier 7 single-hop LEB4 workerPrefix = 0x88888881 (budget = 0)
    static const uint8_t resp_frame[72] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, // Word 0: Stream Header
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 1
        0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, // Word 3: ptr to RegisterResponse (data=2, ptr=2)
        0x00, 0x00, 0x00, 0x00, 0xf9, 0xbe, 0xb4, 0xd9, // Word 4: status=0, networkMagic=0xd9b4bef9
        0x81, 0x88, 0x88, 0x88, 0x00, 0x00, 0x00, 0x00, // Word 5: workerPrefix = 0x88888881 (LE)
        0x05, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 6: serverAgent ptr -> Word 8
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 7: rejectReason null ptr
        0x74, 0x65, 0x73, 0x74, 0x00, 0x00, 0x00, 0x00  // Word 8: serverAgent "test\0"
    };

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT8(0, resp.nonce_budget);
    TEST_ASSERT_EQUAL_HEX32(0x88888881, resp.worker_prefix);
    TEST_ASSERT_EQUAL_HEX32(0xd9b4bef9, resp.network_magic);
}

TEST_CASE("stratum_local decode register response rejects invalid LEB4 hop", "[stratum_local]")
{
    // RegisterResponse with invalid workerPrefix = 0xdeadbeef
    static const uint8_t resp_frame[72] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00,
        0x00, 0x00, 0x00, 0x00, 0xf9, 0xbe, 0xb4, 0xd9,
        0xef, 0xbe, 0xad, 0xde, 0x00, 0x00, 0x00, 0x00, // workerPrefix = 0xdeadbeef (invalid hop)
        0x05, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x74, 0x65, 0x73, 0x74, 0x00, 0x00, 0x00, 0x00
    };

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job raw views", "[stratum_local]")
{
    // Canonical unpacked Cap'n Proto MiningJob frame with 9 data words (296 bytes, 37 words)
    static const uint8_t job_frame[296] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 36)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 2 (miningJob)
        0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x05, 0x00, // Word 3: ptr to MiningJob (data=9, ptr=5)
        0x65, 0x00, 0x00, 0x00, 0x00, 0xe0, 0xff, 0x1f, // Word 4: jobId = 101, versionRollingMask = 0x1fffe000
        0x00, 0x00, 0x10, 0x38, 0x02, 0x00, 0x00, 0x00, // Word 5: jobPrefix = 0x38100000, coinbaseVersion = 2
        0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, // Word 6: coinbaseSequence = 0xFFFFFFFF, coinbaseLockTime = 0
        0x00, 0x00, 0x00, 0x20, 0x00, 0xf1, 0x53, 0x65, // Word 7: version = 0x20000000, ntime = 1700000000
        0x97, 0x8a, 0x05, 0x17, 0x40, 0xd1, 0x0c, 0x00, // Word 8: nbits = 0x17058a97, height = 840000
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 9: totalSats = 362500000 sats
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 10: unallocatedSats = 362500000 sats
        0x9a, 0x0d, 0x01, 0x00, 0x40, 0x1f, 0x00, 0x00, // Word 11: txCount = 3482, templateVoutCount = 1, coinbaseWeightBudget = 8000 WU
        0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 12: graffitiBudget = 32
        0x11, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, // Word 13: scriptSigHead ptr -> Word 18 (len=4)
        0x11, 0x00, 0x00, 0x00, 0x7a, 0x01, 0x00, 0x00, // Word 14: templateVouts ptr -> Word 19 (len=47)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 15: scriptSigTail null ptr
        0x21, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00, // Word 16: merklePath ptr -> Word 25 (len=64)
        0x3d, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 17: prevHash ptr -> Word 33 (len=32)
        0x03, 0x20, 0xa1, 0x07, 0x00, 0x00, 0x00, 0x00, // Word 18: scriptSigHead (4 bytes)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 19: templateVouts bytes 0..7 (0 sats)
        0x26, 0x6a, 0x24, 0xaa, 0x21, 0xa9, 0xed, 0x00, // Word 20: templateVouts bytes 8..15 (SegWit header)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 21: templateVouts bytes 16..23
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 22: templateVouts bytes 24..31
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 23: templateVouts bytes 32..39
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 24: templateVouts bytes 40..46 (padded)
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 25: merklePath[0] [0..7]
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 26: merklePath[0] [8..15]
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 27: merklePath[0] [16..23]
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 28: merklePath[0] [24..31]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 29: merklePath[1] [0..7]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 30: merklePath[1] [8..15]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 31: merklePath[1] [16..23]
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, // Word 32: merklePath[1] [24..31]
        0xab, 0x94, 0x84, 0x91, 0x07, 0x12, 0x65, 0xad, // Word 33: prevHash[0..7]
        0x55, 0x23, 0x51, 0xd0, 0xad, 0x62, 0x57, 0x45, // Word 34: prevHash[8..15]
        0x66, 0x8d, 0xa5, 0x4b, 0x01, 0x72, 0x01, 0x00, // Word 35: prevHash[16..23]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 36: prevHash[24..31]
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(job_frame, sizeof(job_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_MINING_JOB, type);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(job_frame, sizeof(job_frame), &job);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_TRUE(job.job_id == 101);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000, job.version_rolling_mask);
    TEST_ASSERT_EQUAL_HEX32(0x38100000, job.job_prefix);
    TEST_ASSERT_EQUAL_HEX32(2, job.coinbase_version);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, job.coinbase_sequence);
    TEST_ASSERT_EQUAL_UINT32(0, job.coinbase_locktime);
    TEST_ASSERT_EQUAL_HEX32(0x20000000, job.version);
    TEST_ASSERT_EQUAL_UINT32(1700000000, job.ntime);
    TEST_ASSERT_EQUAL_HEX32(0x17058a97, job.nbits);
    TEST_ASSERT_EQUAL_UINT32(840000, job.height);
    TEST_ASSERT_EQUAL_UINT16(3482, job.tx_count);
    TEST_ASSERT_TRUE(job.total_sats == 362500000ULL);
    TEST_ASSERT_TRUE(job.unallocated_sats == 362500000ULL);
    TEST_ASSERT_EQUAL_UINT32(8000, job.coinbase_weight_budget);
    TEST_ASSERT_EQUAL_UINT8(32, job.graffiti_budget);
    TEST_ASSERT_NOT_NULL(job.prev_hash);
    TEST_ASSERT_EQUAL_HEX8(0xab, job.prev_hash[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, job.prev_hash[31]);
    TEST_ASSERT_EQUAL(4, job.scriptsig_head_len);
    TEST_ASSERT_NOT_NULL(job.scriptsig_head);
    TEST_ASSERT_EQUAL_HEX8(0x03, job.scriptsig_head[0]);
    TEST_ASSERT_NULL(job.scriptsig_tail);
    TEST_ASSERT_EQUAL(0, job.scriptsig_tail_len);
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
    uint8_t f[296] __attribute__((aligned(8))) = {0};
    f[4] = 0x24; // seg0_words = 36
    f[12] = 0x01; f[14] = 0x01; // Root struct
    f[16] = 0x02; // disc = 2
    f[28] = 0x09; f[30] = 0x05; // MiningJob struct (data=9, ptr=5)
    f[136] = 0x3d; f[140] = 0xfa; f[141] = 0x00; // invalid length

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects insufficient data words", "[stratum_local]")
{
    // Frame with only 8 data words (< 9) must be rejected
    uint8_t f[296] __attribute__((aligned(8))) = {0};
    f[4] = 0x24;
    f[12] = 0x01; f[14] = 0x01;
    f[16] = 0x02;
    f[28] = 0x08; f[30] = 0x05; // data=8 (< 9)

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects non-multiple-of-32 merklePath length", "[stratum_local]")
{
    uint8_t f[296] __attribute__((aligned(8))) = {0};
    f[4] = 0x24;
    f[12] = 0x01; f[14] = 0x01;
    f[16] = 0x02;
    f[28] = 0x09; f[30] = 0x05;
    // Word 16 (offset 128): merklePath ptr with len = 33 (not a multiple of 32)
    f[128] = 0x21; f[132] = 0x0a; f[133] = 0x01;

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects merklePath exceeding max branches", "[stratum_local]")
{
    uint8_t f[296] __attribute__((aligned(8))) = {0};
    f[4] = 0x24;
    f[12] = 0x01; f[14] = 0x01;
    f[16] = 0x02;
    f[28] = 0x09; f[30] = 0x05;
    // Word 16 (offset 128): merklePath ptr with len = 33 * 32 = 1056 bytes (> 32 branches)
    f[128] = 0x21; f[132] = 0x00; f[133] = 0x21;

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(f, sizeof(f), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local leb4 normative test vectors", "[stratum_local]")
{
    // BIP Section 4.2 & Test Vector Table 9.3: Validation Predicates & Edge Cases
    TEST_ASSERT_EQUAL_UINT8(0, leb4_bits(0x00000000));
    TEST_ASSERT_EQUAL_UINT8(32, leb4_budget(0x00000000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x00000000));
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x00000000));

    TEST_ASSERT_EQUAL_UINT8(4, leb4_bits(0x10000000));
    TEST_ASSERT_EQUAL_UINT8(28, leb4_budget(0x10000000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x10000000));
    TEST_ASSERT_TRUE(leb4_is_valid_hop(0x10000000));

    TEST_ASSERT_EQUAL_UINT8(4, leb4_bits(0x70000000));
    TEST_ASSERT_EQUAL_UINT8(28, leb4_budget(0x70000000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x70000000));
    TEST_ASSERT_TRUE(leb4_is_valid_hop(0x70000000));

    TEST_ASSERT_EQUAL_UINT8(8, leb4_bits(0x81000000));
    TEST_ASSERT_EQUAL_UINT8(24, leb4_budget(0x81000000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x81000000));
    TEST_ASSERT_TRUE(leb4_is_valid_hop(0x81000000));

    TEST_ASSERT_EQUAL_UINT8(12, leb4_bits(0x88100000));
    TEST_ASSERT_EQUAL_UINT8(20, leb4_budget(0x88100000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x88100000));
    TEST_ASSERT_TRUE(leb4_is_valid_hop(0x88100000));

    TEST_ASSERT_EQUAL_UINT8(12, leb4_bits(0x38100000));
    TEST_ASSERT_EQUAL_UINT8(20, leb4_budget(0x38100000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x38100000));
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x38100000)); // multi-hop path, not single hop

    TEST_ASSERT_EQUAL_UINT8(20, leb4_bits(0x38152000));
    TEST_ASSERT_EQUAL_UINT8(12, leb4_budget(0x38152000));
    TEST_ASSERT_TRUE(leb4_is_valid_path(0x38152000));
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x38152000));

    // Adversarial / Invalid cases
    TEST_ASSERT_FALSE(leb4_is_valid_path(0x80000000));
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x80000000));
    TEST_ASSERT_FALSE(leb4_is_valid_path(0x88000000));
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x88000000));
    TEST_ASSERT_FALSE(leb4_is_valid_path(0x10200000)); // zero gap
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x10200000));
    TEST_ASSERT_FALSE(leb4_is_valid_path(0x01000000)); // leading zero
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x01000000));
    TEST_ASSERT_FALSE(leb4_is_valid_path(0x88888888)); // 8 continuations
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0x88888888));
    TEST_ASSERT_FALSE(leb4_is_valid_path(0xFFFFFFFF));
    TEST_ASSERT_FALSE(leb4_is_valid_hop(0xFFFFFFFF));

    // Table 9.2: Multi-Hop Associative Composition
    uint32_t p1 = 0x30000000; // slot 2
    uint32_t p2 = 0x81000000; // slot 7
    uint32_t p3 = 0x50000000; // slot 4
    uint32_t p4 = 0x20000000; // slot 1

    uint32_t c12 = 0;
    TEST_ASSERT_TRUE(leb4_combine(p1, p2, &c12));
    TEST_ASSERT_EQUAL_HEX32(0x38100000, c12);
    TEST_ASSERT_EQUAL_UINT8(12, leb4_bits(c12));

    uint32_t c123 = 0;
    TEST_ASSERT_TRUE(leb4_combine(c12, p3, &c123));
    TEST_ASSERT_EQUAL_HEX32(0x38150000, c123);
    TEST_ASSERT_EQUAL_UINT8(16, leb4_bits(c123));

    uint32_t c1234 = 0;
    TEST_ASSERT_TRUE(leb4_combine(c123, p4, &c1234));
    TEST_ASSERT_EQUAL_HEX32(0x38152000, c1234);
    TEST_ASSERT_EQUAL_UINT8(20, leb4_bits(c1234));
    TEST_ASSERT_EQUAL_UINT8(12, leb4_budget(c1234));

    // Nonce derivation from Table 9.2: effectivePrefix = 0x38152000, counter = 0xABC
    uint32_t wn = leb4_make_worker_nonce(c1234, 0xABC);
    TEST_ASSERT_EQUAL_HEX32(0x38152ABC, wn);
    TEST_ASSERT_TRUE(leb4_is_valid_worker_nonce(wn, c1234));
    TEST_ASSERT_FALSE(leb4_is_valid_worker_nonce(0x38153ABC, c1234)); // wrong prefix
}

TEST_CASE("stratum_local encode submit share minimal delegated", "[stratum_local]")
{
    // Minimal delegated submit matching BIP Test Vector 4:
    // shareId = 83 (0x53), minerVoutCount = 0, jobId = 101 (0x65),
    // nonce = 0x12345678, ntime = 1700000010 (0x6553f10a), version = 0x20002000,
    // workerNonce = 0x04030201, empty graffiti and empty minerVouts
    stratum_local_submit_share_t share = {
        .share_id = 83,
        .job_id = 101,
        .nonce = 0x12345678,
        .ntime = 1700000010,
        .version = 0x20002000,
        .miner_vout_count = 0,
        .worker_nonce = 0x04030201,
        .graffiti = NULL,
        .graffiti_len = 0,
        .miner_vouts = NULL,
        .miner_vouts_len = 0
    };

    // Golden wire vector from BIP test-vectors.md (Test Vector 4: 72 bytes, 9 words)
    static const uint8_t golden_delegated[72] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, // Word 0: Stream Header (8 words)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 3 (submitShare)
        0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00, // Word 3: ptr to SubmitShare (data=3, ptr=2)
        0x53, 0x00, 0x00, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=83, minerVoutCount=0, jobId=101
        0x78, 0x56, 0x34, 0x12, 0x0a, 0xf1, 0x53, 0x65, // Word 5: nonce=0x12345678, ntime=1700000010
        0x00, 0x20, 0x00, 0x20, 0x01, 0x02, 0x03, 0x04, // Word 6: version=0x20002000, workerNonce=0x04030201
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 7: null graffiti ptr
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 8: null minerVouts ptr
    };

    uint8_t buf[256] __attribute__((aligned(8)));
    size_t len = stratum_local_encode_submit_share(&share, buf, sizeof(buf));
    TEST_ASSERT_EQUAL(sizeof(golden_delegated), len);
    TEST_ASSERT_EQUAL_MEMORY(golden_delegated, buf, sizeof(golden_delegated));

    stratum_local_msg_type_t type = stratum_local_get_msg_type(buf, len);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SUBMIT_SHARE, type);
}

TEST_CASE("stratum_local encode submit share with miner vouts", "[stratum_local]")
{
    // Decentralized / Solo mode matching BIP Test Vector 5:
    // shareId = 84, jobId = 101, nonce = 0x12345679, ntime = 1700000010, version = 0x20002000,
    // workerNonce = 0x04030201, graffiti = "axe01", minerVouts = 34-byte TxOut
    static const uint8_t dummy_txout[34] = {
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // 362,500,000 sats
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
        .miner_vout_count = 1,
        .worker_nonce = 0x04030201,
        .graffiti = (const uint8_t *)"axe01",
        .graffiti_len = 5,
        .miner_vouts = dummy_txout,
        .miner_vouts_len = sizeof(dummy_txout)
    };

    // Golden wire vector from BIP test-vectors.md (Test Vector 5: 120 bytes, 15 words)
    static const uint8_t golden_submit[120] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, // Word 0: Stream Header (14 words)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 3 (submitShare)
        0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00, // Word 3: ptr to SubmitShare (data=3, ptr=2)
        0x54, 0x00, 0x01, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=84, minerVoutCount=1, jobId=101
        0x79, 0x56, 0x34, 0x12, 0x0a, 0xf1, 0x53, 0x65, // Word 5: nonce=0x12345679, ntime=1700000010
        0x00, 0x20, 0x00, 0x20, 0x01, 0x02, 0x03, 0x04, // Word 6: version=0x20002000, workerNonce=0x04030201
        0x05, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x00, // Word 7: graffiti ptr -> Word 9 (len=5)
        0x05, 0x00, 0x00, 0x00, 0x12, 0x01, 0x00, 0x00, // Word 8: minerVouts ptr -> Word 10 (len=34)
        0x61, 0x78, 0x65, 0x30, 0x31, 0x00, 0x00, 0x00, // Word 9: graffiti "axe01"
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 10: 362500000 sats
        0x19, 0x76, 0xa9, 0x14, 0x11, 0x11, 0x11, 0x11, // Word 11: scriptPubKey len + prefix
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, // Word 12
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, // Word 13
        0x88, 0xac, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 14
    };

    uint8_t buf[256] __attribute__((aligned(8)));
    size_t len = stratum_local_encode_submit_share(&share, buf, sizeof(buf));
    TEST_ASSERT_EQUAL(sizeof(golden_submit), len);
    TEST_ASSERT_EQUAL_MEMORY(golden_submit, buf, sizeof(golden_submit));
}

TEST_CASE("stratum_local decode share response", "[stratum_local]")
{
    // Canonical ShareResponse frame matching test-vectors.md (Test Vector 6: 48 bytes, 6 words)
    // shareId=84, jobId=101, status=ACCEPTED (0), blockFound=false, reason=null pointer (empty string)
    static const uint8_t sresp_frame[48] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 5)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr (data=1, ptr=1, offset=0)
        0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 4 (shareResponse)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 3: ptr to ShareResponse (data=1, ptr=1, offset=0)
        0x54, 0x00, 0x00, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=84, blockFound=0, status=0 (accepted), jobId=101
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 5: reason null pointer (empty string on accepted)
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(sresp_frame, sizeof(sresp_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SHARE_RESPONSE, type);

    stratum_local_share_resp_t resp;
    esp_err_t err = stratum_local_decode_share_response(sresp_frame, sizeof(sresp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT8(84, resp.share_id);
    TEST_ASSERT_TRUE(resp.job_id == 101);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_SHARE_ACCEPTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("", resp.reason);
    TEST_ASSERT_FALSE(resp.block_found);
}

TEST_CASE("stratum_local decode share response stale", "[stratum_local]")
{
    // ShareResponse frame with status = STALE (1), reason = "stale-prevhash"
    static const uint8_t sresp_stale[64] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 7)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 4 (shareResponse)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 3: ptr to ShareResponse
        0x54, 0x00, 0x01, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=84, blockFound=0, status=1 (stale), jobId=101
        0x01, 0x00, 0x00, 0x00, 0x7a, 0x00, 0x00, 0x00, // Word 5: reason List ptr (len=15, Word 6)
        0x73, 0x74, 0x61, 0x6c, 0x65, 0x2d, 0x70, 0x72, // Word 6: "stale-pr"
        0x65, 0x76, 0x68, 0x61, 0x73, 0x68, 0x00, 0x00  // Word 7: "evhash\0\0"
    };

    stratum_local_share_resp_t resp;
    esp_err_t err = stratum_local_decode_share_response(sresp_stale, sizeof(sresp_stale), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT8(84, resp.share_id);
    TEST_ASSERT_TRUE(resp.job_id == 101);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_SHARE_STALE, resp.status);
    TEST_ASSERT_EQUAL_STRING("stale-prevhash", resp.reason);
    TEST_ASSERT_FALSE(resp.block_found);
}

TEST_CASE("stratum_local decode share response rejected", "[stratum_local]")
{
    // ShareResponse frame with status = REJECTED (2), reason = "low-difficulty"
    static const uint8_t sresp_rejected[64] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 7)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 4 (shareResponse)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 3: ptr to ShareResponse
        0x54, 0x00, 0x02, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=84, blockFound=0, status=2 (rejected), jobId=101
        0x01, 0x00, 0x00, 0x00, 0x7a, 0x00, 0x00, 0x00, // Word 5: reason List ptr (len=15, Word 6)
        0x6c, 0x6f, 0x77, 0x2d, 0x64, 0x69, 0x66, 0x66, // Word 6: "low-diff"
        0x69, 0x63, 0x75, 0x6c, 0x74, 0x79, 0x00, 0x00  // Word 7: "iculty\0\0"
    };

    stratum_local_share_resp_t resp;
    esp_err_t err = stratum_local_decode_share_response(sresp_rejected, sizeof(sresp_rejected), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT8(84, resp.share_id);
    TEST_ASSERT_TRUE(resp.job_id == 101);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_SHARE_REJECTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("low-difficulty", resp.reason);
    TEST_ASSERT_FALSE(resp.block_found);
}

TEST_CASE("stratum_local decode set target", "[stratum_local]")
{
    // Canonical SetTarget frame matching test-vectors.md (Test Vector 7: 72 bytes, 9 words)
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

TEST_CASE("stratum_local end-to-end delegated mode cryptographic derivation", "[stratum_local]")
{
    // BIP Test Vector 8.1: Delegated Mode (TV2 + TV3 + TV4)
    // Legacy Coinbase: 106 bytes
    static const uint8_t golden_coinbase[106] = {
        0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xff, 0xff, 0xff, 0xff, 0x08, 0x03, 0x20, 0xa1, 0x07, 0x01, 0x02,
        0x03, 0x04, 0xff, 0xff, 0xff, 0xff, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x26, 0x6a, 0x24, 0xaa, 0x21, 0xa9, 0xed, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };

    // Calculate coinbase Leaf 0 hash
    uint8_t leaf0[32];
    bool hash_ok = calculate_coinbase_tx_hash_bin(golden_coinbase, sizeof(golden_coinbase),
                                                  NULL, 0, NULL, 0, NULL, 0, leaf0);
    TEST_ASSERT_TRUE(hash_ok);

    // Leaf 0 hash expected: c880f0e5dac68f0f73e15c2b5c3842b7edd799e9dd5cea17aace2872f2b14a2e
    static const uint8_t expected_leaf0[32] = {
        0xc8, 0x80, 0xf0, 0xe5, 0xda, 0xc6, 0x8f, 0x0f, 0x73, 0xe1, 0x5c, 0x2b,
        0x5c, 0x38, 0x42, 0xb7, 0xed, 0xd7, 0x99, 0xe9, 0xdd, 0x5c, 0xea, 0x17,
        0xaa, 0xce, 0x28, 0x72, 0xf2, 0xb1, 0x4a, 0x2e
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_leaf0, leaf0, 32);

    // Merkle branches from TV3
    static const uint8_t merkle_branches[2][32] = {
        { 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
          0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa },
        { 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
          0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb }
    };

    uint8_t merkle_root[32];
    calculate_merkle_root_hash(leaf0, merkle_branches, 2, merkle_root);

    // Merkle root expected: 5dc283d28b1c551aab77e670c9efdc1bb6453c9bb57d2275d35d9f24e400f1d1
    static const uint8_t expected_root[32] = {
        0x5d, 0xc2, 0x83, 0xd2, 0x8b, 0x1c, 0x55, 0x1a, 0xab, 0x77, 0xe6, 0x70,
        0xc9, 0xef, 0xdc, 0x1b, 0xb6, 0x45, 0x3c, 0x9b, 0xb5, 0x7d, 0x22, 0x75,
        0xd3, 0x5d, 0x9f, 0x24, 0xe4, 0x00, 0xf1, 0xd1
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_root, merkle_root, 32);

    // Block header: 80 bytes
    // version = 0x20002000, prevHash, merkle_root, ntime = 0x6553f10a, nbits = 0x17058a97, nonce = 0x12345678
    asic_job_t ajob = {
        .version = 0x20002000,
        .ntime = 0x6553f10a,
        .nbits = 0x17058a97
    };
    static const uint8_t prev_hash[32] = {
        0xab, 0x94, 0x84, 0x91, 0x07, 0x12, 0x65, 0xad, 0x55, 0x23, 0x51, 0xd0,
        0xad, 0x62, 0x57, 0x45, 0x66, 0x8d, 0xa5, 0x4b, 0x01, 0x72, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    memcpy(ajob.prev_hash, prev_hash, 32);
    memcpy(ajob.merkle_root, merkle_root, 32);

    uint8_t header[80];
    asic_job_header(&ajob, 0x12345678, 0x20002000, header);

    uint8_t header_pow[32];
    double_sha256_bin(header, 80, header_pow);

    // PoW hash expected: 7b1e9f0808487d46e91b69162c478d22256f9ab3db6bb3eb23e65f401410baff
    static const uint8_t expected_pow[32] = {
        0x7b, 0x1e, 0x9f, 0x08, 0x08, 0x48, 0x7d, 0x46, 0xe9, 0x1b, 0x69, 0x16,
        0x2c, 0x47, 0x8d, 0x22, 0x25, 0x6f, 0x9a, 0xb3, 0xdb, 0x6b, 0xb3, 0xeb,
        0x23, 0xe6, 0x5f, 0x40, 0x14, 0x10, 0xba, 0xff
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_pow, header_pow, 32);
}

TEST_CASE("stratum_local end-to-end autonomous mode cryptographic derivation", "[stratum_local]")
{
    // BIP Test Vector 8.2: Autonomous / Solo Mode (TV2 + TV3 + TV5)
    // Legacy Coinbase: 145 bytes
    static const uint8_t golden_coinbase[145] = {
        0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xff, 0xff, 0xff, 0xff, 0x0d, 0x03, 0x20, 0xa1, 0x07, 0x01, 0x02,
        0x03, 0x04, 0x61, 0x78, 0x65, 0x30, 0x31, 0xff, 0xff, 0xff, 0xff, 0x02,
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, 0x19, 0x76, 0xa9, 0x14,
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x88, 0xac, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x26, 0x6a, 0x24, 0xaa, 0x21, 0xa9,
        0xed, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00
    };

    uint8_t leaf0[32];
    bool hash_ok = calculate_coinbase_tx_hash_bin(golden_coinbase, sizeof(golden_coinbase),
                                                  NULL, 0, NULL, 0, NULL, 0, leaf0);
    TEST_ASSERT_TRUE(hash_ok);

    // Leaf 0 hash expected: d2a6b6f614c578d9a142949a8a3c259c82325dcb03fba7f992bef21378156bf7
    static const uint8_t expected_leaf0[32] = {
        0xd2, 0xa6, 0xb6, 0xf6, 0x14, 0xc5, 0x78, 0xd9, 0xa1, 0x42, 0x94, 0x9a,
        0x8a, 0x3c, 0x25, 0x9c, 0x82, 0x32, 0x5d, 0xcb, 0x03, 0xfb, 0xa7, 0xf9,
        0x92, 0xbe, 0xf2, 0x13, 0x78, 0x15, 0x6b, 0xf7
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_leaf0, leaf0, 32);

    static const uint8_t merkle_branches[2][32] = {
        { 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
          0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa },
        { 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
          0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb }
    };

    uint8_t merkle_root[32];
    calculate_merkle_root_hash(leaf0, merkle_branches, 2, merkle_root);

    // Merkle root expected: 9abbeb3486f4d07fe1983c0587ce2a70d7902ecf6daca5bed2c732406f19062d
    static const uint8_t expected_root[32] = {
        0x9a, 0xbb, 0xeb, 0x34, 0x86, 0xf4, 0xd0, 0x7f, 0xe1, 0x98, 0x3c, 0x05,
        0x87, 0xce, 0x2a, 0x70, 0xd7, 0x90, 0x2e, 0xcf, 0x6d, 0xac, 0xa5, 0xbe,
        0xd2, 0xc7, 0x32, 0x40, 0x6f, 0x19, 0x06, 0x2d
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_root, merkle_root, 32);

    asic_job_t ajob = {
        .version = 0x20002000,
        .ntime = 0x6553f10a,
        .nbits = 0x17058a97
    };
    static const uint8_t prev_hash[32] = {
        0xab, 0x94, 0x84, 0x91, 0x07, 0x12, 0x65, 0xad, 0x55, 0x23, 0x51, 0xd0,
        0xad, 0x62, 0x57, 0x45, 0x66, 0x8d, 0xa5, 0x4b, 0x01, 0x72, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    memcpy(ajob.prev_hash, prev_hash, 32);
    memcpy(ajob.merkle_root, merkle_root, 32);

    uint8_t header[80];
    asic_job_header(&ajob, 0x12345679, 0x20002000, header);

    uint8_t header_pow[32];
    double_sha256_bin(header, 80, header_pow);

    // PoW hash expected: 9f46036e87c7f63138cb261a051130464a6627b2c0e81a5dadf127f59751a9de
    static const uint8_t expected_pow[32] = {
        0x9f, 0x46, 0x03, 0x6e, 0x87, 0xc7, 0xf6, 0x31, 0x38, 0xcb, 0x26, 0x1a,
        0x05, 0x11, 0x30, 0x46, 0x4a, 0x66, 0x27, 0xb2, 0xc0, 0xe8, 0x1a, 0x5d,
        0xad, 0xf1, 0x27, 0xf5, 0x97, 0x51, 0xa9, 0xde
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_pow, header_pow, 32);
}

TEST_CASE("stratum_local unaligned payload rejection", "[stratum_local]")
{
    uint8_t raw[80] __attribute__((aligned(8))) = {0};
    raw[4] = 0x08; // seg0_words = 8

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
}
