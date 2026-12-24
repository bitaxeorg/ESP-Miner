#include "unity.h"
#include "stratum_local_protocol.h"
#include "capnp_wire.h"
#include "mining.h"
#include "coinbase_decoder.h"
#include "miner_job.h"
#include "utils.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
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
    // Canonical unpacked Cap'n Proto RegisterResponse frame matching BIP test-vectors.md (Test Vector 2: 96 bytes, 12 words)
    // status=ACCEPTED (0), serverIdentity="pool01", serverAgent="ready", networkMagic=0xd9b4bef9, sessionExtranonce={0x01, 0x02, 0x03, 0x04}
    static const uint8_t resp_frame[96] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0b, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 11)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer (data=1, ptr=1, offset=0)
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 1 (registerResponse)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, // Word 3: ptr to RegisterResponse (data=1, ptr=4)
        0x00, 0x00, 0x00, 0x00, 0xf9, 0xbe, 0xb4, 0xd9, // Word 4: status=0, padding=0, networkMagic=0xd9b4bef9
        0x0d, 0x00, 0x00, 0x00, 0x3a, 0x00, 0x00, 0x00, // Word 5: serverIdentity ptr -> Word 9 (len=7)
        0x0d, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 6: serverAgent ptr -> Word 10 (len=6)
        0x0d, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, // Word 7: sessionExtranonce ptr -> Word 11 (len=4)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 8: rejectReason null ptr
        0x70, 0x6f, 0x6f, 0x6c, 0x30, 0x31, 0x00, 0x00, // Word 9: "pool01\0"
        0x72, 0x65, 0x61, 0x64, 0x79, 0x00, 0x00, 0x00, // Word 10: "ready\0"
        0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00  // Word 11: sessionExtranonce: 01 02 03 04
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(resp_frame, sizeof(resp_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_REGISTER_RESPONSE, type);

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_REG_ACCEPTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("pool01", resp.server_identity);
    TEST_ASSERT_EQUAL_STRING("ready", resp.server_agent);
    TEST_ASSERT_EQUAL_HEX32(0xd9b4bef9, resp.network_magic);
    TEST_ASSERT_EQUAL(4, resp.session_extranonce_len);
    static const uint8_t expected_en1[4] = {0x01, 0x02, 0x03, 0x04};
    TEST_ASSERT_EQUAL_MEMORY(expected_en1, resp.session_extranonce, 4);
    TEST_ASSERT_EQUAL_STRING("", resp.reject_reason);
}

TEST_CASE("stratum_local decode register response with serverIdentity", "[stratum_local]")
{
    // RegisterResponse with 4 pointers: serverIdentity, serverAgent, sessionExtranonce, rejectReason
    // status=ACCEPTED (0), serverIdentity="ocean-primary", serverAgent="ready", networkMagic=0xd9b4bef9, en1={0x01,0x02,0x03,0x04}
    static const uint8_t resp_frame[104] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 12)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer (data=1, ptr=1, offset=0)
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 1 (registerResponse)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, // Word 3: ptr to RegisterResponse (data=1, ptr=4)
        0x00, 0x00, 0x00, 0x00, 0xf9, 0xbe, 0xb4, 0xd9, // Word 4: status=0, padding=0, networkMagic=0xd9b4bef9
        0x0d, 0x00, 0x00, 0x00, 0x72, 0x00, 0x00, 0x00, // Word 5: serverIdentity ptr -> Word 9 (offset=3, len=14)
        0x11, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, // Word 6: serverAgent ptr -> Word 11 (offset=4, len=6)
        0x11, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, // Word 7: sessionExtranonce ptr -> Word 12 (offset=4, len=4)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 8: rejectReason null ptr
        0x6f, 0x63, 0x65, 0x61, 0x6e, 0x2d, 0x70, 0x72, // Word 9: "ocean-pr"
        0x69, 0x6d, 0x61, 0x72, 0x79, 0x00, 0x00, 0x00, // Word 10: "imary\0\0\0"
        0x72, 0x65, 0x61, 0x64, 0x79, 0x00, 0x00, 0x00, // Word 11: "ready\0\0\0"
        0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00  // Word 12: 0x01 0x02 0x03 0x04
    };

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response(resp_frame, sizeof(resp_frame), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_REG_ACCEPTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("ocean-primary", resp.server_identity);
    TEST_ASSERT_EQUAL_STRING("ready", resp.server_agent);
    TEST_ASSERT_EQUAL_HEX32(0xd9b4bef9, resp.network_magic);
    TEST_ASSERT_EQUAL(4, resp.session_extranonce_len);
    static const uint8_t expected_en1[4] = {0x01, 0x02, 0x03, 0x04};
    TEST_ASSERT_EQUAL_MEMORY(expected_en1, resp.session_extranonce, 4);
    TEST_ASSERT_EQUAL_STRING("", resp.reject_reason);
}

TEST_CASE("stratum_local decode register response rejects empty sessionExtranonce on accept", "[stratum_local]")
{
    // RegisterResponse with status=ACCEPTED but null/empty sessionExtranonce
    uint64_t words[10] __attribute__((aligned(8))) = {0};
    words[0] = capnp_make_single_segment_header(9);
    words[1] = capnp_make_struct_ptr(0, 1, 1);
    words[2] = STRATUM_LOCAL_MSG_REGISTER_RESPONSE;
    words[3] = capnp_make_struct_ptr(0, 1, 4);
    words[4] = ((uint64_t)0xd9b4bef9U << 32);
    size_t cur = 9;
    TEST_ASSERT_TRUE(capnp_append_text(words, 10, 6, &cur, "test"));

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response((const uint8_t *)words, sizeof(words), &resp);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode register response rejected", "[stratum_local]")
{
    // RegisterResponse with status=REJECTED (2), rejectReason="unauthorized-worker"
    uint64_t words[13] __attribute__((aligned(8))) = {0};
    words[0] = capnp_make_single_segment_header(12);
    words[1] = capnp_make_struct_ptr(0, 1, 1);
    words[2] = STRATUM_LOCAL_MSG_REGISTER_RESPONSE;
    words[3] = capnp_make_struct_ptr(0, 1, 4);
    words[4] = (uint64_t)STRATUM_LOCAL_REG_REJECTED | ((uint64_t)0xd9b4bef9U << 32);
    size_t cur = 9;
    TEST_ASSERT_TRUE(capnp_append_text(words, 13, 6, &cur, "test"));
    TEST_ASSERT_TRUE(capnp_append_text(words, 13, 8, &cur, "unauthorized-worker"));

    stratum_local_register_resp_t resp;
    esp_err_t err = stratum_local_decode_register_response((const uint8_t *)words, sizeof(words), &resp);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_REG_REJECTED, resp.status);
    TEST_ASSERT_EQUAL_STRING("unauthorized-worker", resp.reject_reason);
}

static const uint8_t s_valid_job_frame[296] __attribute__((aligned(8))) = {
    0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 36)
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 2 (miningJob)
    0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x06, 0x00, // Word 3: ptr to MiningJob (data=8, ptr=6)
    0x65, 0x00, 0x00, 0x00, 0xe0, 0xff, 0xff, 0x1f, // Word 4: jobId = 101, versionRollingMask = 0x1fffffe0
    0x02, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, // Word 5: coinbaseVersion = 2, coinbaseSequence = 0xFFFFFFFF
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, // Word 6: coinbaseLockTime = 0, templateVoutCount = 1, txCount = 4
    0x00, 0x00, 0x00, 0x20, 0x00, 0xf1, 0x53, 0x65, // Word 7: version = 0x20000000, ntime = 1700000000
    0x97, 0x8a, 0x05, 0x17, 0x40, 0xd1, 0x0c, 0x00, // Word 8: nbits = 0x17058a97, height = 840000
    0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 9: totalSats = 362500000 sats
    0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 10: unallocatedSats = 362500000 sats
    0x40, 0x1f, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, // Word 11: coinbaseWeightBudget = 8000, graffitiBudget = 32, scriptSigLen = 0, padding = 0
    0x15, 0x00, 0x00, 0x00, 0x3a, 0x00, 0x00, 0x00, // Word 12: scriptSigHead ptr -> Word 18 (len=7)
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 13: templateGraffiti ptr (null)
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 14: scriptSigTail ptr (null)
    0x0d, 0x00, 0x00, 0x00, 0x7a, 0x01, 0x00, 0x00, // Word 15: templateVouts ptr -> Word 19 (len=47)
    0x21, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00, // Word 16: merklePath ptr -> Word 25 (len=64)
    0x3d, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 17: prevHash ptr -> Word 33 (len=32)
    0x03, 0x20, 0xa1, 0x07, 0x53, 0x4c, 0xff, 0x00, // Word 18: scriptSigHead (7 bytes: BIP 34 height + "SL\xff")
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

TEST_CASE("stratum_local decode mining job raw views", "[stratum_local]")
{
    stratum_local_msg_type_t type = stratum_local_get_msg_type(s_valid_job_frame, sizeof(s_valid_job_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_MINING_JOB, type);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(s_valid_job_frame, sizeof(s_valid_job_frame), &job);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_TRUE(job.job_id == 101);
    TEST_ASSERT_EQUAL_HEX32(0x1fffffe0, job.version_rolling_mask);
    TEST_ASSERT_EQUAL_HEX32(2, job.coinbase_version);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFF, job.coinbase_sequence);
    TEST_ASSERT_EQUAL_UINT32(0, job.coinbase_locktime);
    TEST_ASSERT_EQUAL_HEX32(0x20000000, job.version);
    TEST_ASSERT_EQUAL_UINT32(1700000000, job.ntime);
    TEST_ASSERT_EQUAL_HEX32(0x17058a97, job.nbits);
    TEST_ASSERT_EQUAL_UINT32(840000, job.height);
    TEST_ASSERT_EQUAL_UINT16(4, job.tx_count);
    TEST_ASSERT_TRUE(job.total_sats == 362500000ULL);
    TEST_ASSERT_TRUE(job.unallocated_sats == 362500000ULL);
    TEST_ASSERT_EQUAL_UINT32(8000, job.coinbase_weight_budget);
    TEST_ASSERT_EQUAL_UINT8(32, job.graffiti_budget);
    TEST_ASSERT_EQUAL_UINT8(0, job.script_sig_len);
    TEST_ASSERT_NOT_NULL(job.prev_hash);
    TEST_ASSERT_EQUAL_HEX8(0xab, job.prev_hash[0]);
    TEST_ASSERT_EQUAL_HEX8(0x00, job.prev_hash[31]);
    TEST_ASSERT_EQUAL(7, job.scriptsig_head_len);
    TEST_ASSERT_NOT_NULL(job.scriptsig_head);
    TEST_ASSERT_EQUAL_HEX8(0x03, job.scriptsig_head[0]);
    TEST_ASSERT_NULL(job.template_graffiti);
    TEST_ASSERT_EQUAL(0, job.template_graffiti_len);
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

TEST_CASE("stratum_local decode mining job allows empty merklePath at segment boundary", "[stratum_local]")
{
    uint64_t words[37] __attribute__((aligned(8)));
    memcpy(words, s_valid_job_frame, sizeof(s_valid_job_frame));
    // Set tx_count = 1 (word 6 high 16 bits) and merklePath (word 16) to empty byte list pointing at target == total_words (word 37, offset = 37 - 17 = 20)
    words[6] = (words[6] & 0x0000FFFFFFFFFFFFULL) | (1ULL << 48);
    words[16] = capnp_make_list_ptr(20, CAPNP_ELEM_SIZE_1BYTE, 0);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job((const uint8_t *)words, sizeof(words), &job);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL(0, job.merkle_path_count);
    TEST_ASSERT_NULL(job.merkle_path);
}

TEST_CASE("stratum_local decode mining job rejects invalid prevHash length", "[stratum_local]")
{
    uint64_t words[37] __attribute__((aligned(8)));
    memcpy(words, s_valid_job_frame, sizeof(s_valid_job_frame));
    // Mutate only prevHash (word 17) to length 31 (valid bounds, invalid exact length)
    words[17] = capnp_make_list_ptr(15, CAPNP_ELEM_SIZE_1BYTE, 31);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job((const uint8_t *)words, sizeof(words), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects insufficient data words", "[stratum_local]")
{
    uint64_t words[37] __attribute__((aligned(8)));
    memcpy(words, s_valid_job_frame, sizeof(s_valid_job_frame));
    words[3] = capnp_make_struct_ptr(0, 7, 6); // data=7 (< 8)

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job((const uint8_t *)words, sizeof(words), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects non-multiple-of-32 merklePath length", "[stratum_local]")
{
    uint64_t words[37] __attribute__((aligned(8)));
    memcpy(words, s_valid_job_frame, sizeof(s_valid_job_frame));
    // Mutate only merklePath (word 16) to length 33 (within bounds, not a multiple of 32)
    words[16] = capnp_make_list_ptr(8, CAPNP_ELEM_SIZE_1BYTE, 33);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job((const uint8_t *)words, sizeof(words), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local decode mining job rejects merklePath exceeding max branches", "[stratum_local]")
{
    // Allocate enough segment space for 33 branches (1056 bytes = 132 words) starting at word 37
    uint64_t words[169] __attribute__((aligned(8))) = {0};
    memcpy(words, s_valid_job_frame, sizeof(s_valid_job_frame));
    words[0] = capnp_make_single_segment_header(168);
    // Point merklePath (word 16) to word 37 (offset = 37 - 17 = 20) with 33 * 32 = 1056 bytes
    words[16] = capnp_make_list_ptr(20, CAPNP_ELEM_SIZE_1BYTE, 33 * 32);

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job((const uint8_t *)words, sizeof(words), &job);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, err);
}

TEST_CASE("stratum_local encode submit share minimal delegated", "[stratum_local]")
{
    // Minimal delegated submit matching BIP Test Vector 4:
    // shareId = 83 (0x53), targetId = 1, minerVoutCount = 0, jobId = 101 (0x65),
    // nonce = 0x12345678, ntime = 1700000010 (0x6553f10a), version = 0x20002000,
    // minerExtranonce = {0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x02, 0x01} (8 bytes), empty graffiti and empty minerVouts.
    // The 8-byte extranonce makes the legacy coinbase 113 bytes, so the need is 113 * 4 + 36 = 488 WU.
    static const uint8_t miner_en[8] = {0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x02, 0x01};
    stratum_local_submit_share_t share = {
        .share_id = 83,
        .target_id = 1,
        .job_id = 101,
        .nonce = 0x12345678,
        .ntime = 1700000010,
        .version = 0x20002000,
        .miner_vout_count = 0,
        .miner_extranonce = miner_en,
        .miner_extranonce_len = sizeof(miner_en),
        .miner_graffiti = NULL,
        .miner_graffiti_len = 0,
        .miner_vouts = NULL,
        .miner_vouts_len = 0,
        .coinbase_weight_need = 488
    };

    // Golden wire vector from BIP Test Vector 4 (88 bytes, 11 words)
    static const uint8_t golden_delegated[88] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, // Word 0: Stream Header (10 words)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 3 (submitShare)
        0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, // Word 3: ptr to SubmitShare (data=3, ptr=3)
        0x53, 0x01, 0x00, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=83, targetId=1, minerVoutCount=0, jobId=101
        0x78, 0x56, 0x34, 0x12, 0x0a, 0xf1, 0x53, 0x65, // Word 5: nonce=0x12345678, ntime=1700000010
        0x00, 0x20, 0x00, 0x20, 0xe8, 0x01, 0x00, 0x00, // Word 6: version=0x20002000, coinbaseWeightNeed=488
        0x09, 0x00, 0x00, 0x00, 0x42, 0x00, 0x00, 0x00, // Word 7: minerExtranonce ptr -> Word 10 (len=8)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 8: null graffiti ptr
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 9: null minerVouts ptr
        0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x02, 0x01  // Word 10: minerExtranonce Data (8 bytes)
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
    // shareId = 84, targetId = 1, jobId = 101, nonce = 0x12345679, ntime = 1700000010, version = 0x20002000,
    // minerExtranonce = {0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x02, 0x01} (8 bytes), graffiti = "axe01", minerVouts = 34-byte TxOut,
    // coinbaseWeightNeed = 644 WU
    static const uint8_t dummy_txout[34] = {
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // 362,500,000 sats
        0x19, 0x76, 0xa9, 0x14,                          // scriptPubKey len + prefix
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x11, 0x11, 0x11, 0x11,
        0x88, 0xac
    };
    static const uint8_t miner_en[8] = {0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x02, 0x01};

    stratum_local_submit_share_t share = {
        .share_id = 84,
        .target_id = 1,
        .job_id = 101,
        .nonce = 0x12345679,
        .ntime = 1700000010,
        .version = 0x20002000,
        .miner_vout_count = 1,
        .miner_extranonce = miner_en,
        .miner_extranonce_len = sizeof(miner_en),
        .miner_graffiti = (const uint8_t *)"axe01",
        .miner_graffiti_len = 5,
        .miner_vouts = dummy_txout,
        .miner_vouts_len = sizeof(dummy_txout),
        .coinbase_weight_need = 644
    };

    // Golden wire vector from BIP test-vectors.md (Test Vector 5: 136 bytes, 17 words)
    static const uint8_t golden_submit[136] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, // Word 0: Stream Header (16 words)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 3 (submitShare)
        0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, // Word 3: ptr to SubmitShare (data=3, ptr=3)
        0x54, 0x01, 0x01, 0x00, 0x65, 0x00, 0x00, 0x00, // Word 4: shareId=84, targetId=1, minerVoutCount=1, jobId=101
        0x79, 0x56, 0x34, 0x12, 0x0a, 0xf1, 0x53, 0x65, // Word 5: nonce=0x12345679, ntime=1700000010
        0x00, 0x20, 0x00, 0x20, 0x84, 0x02, 0x00, 0x00, // Word 6: version=0x20002000, coinbaseWeightNeed=644
        0x09, 0x00, 0x00, 0x00, 0x42, 0x00, 0x00, 0x00, // Word 7: minerExtranonce ptr -> Word 10 (len=8)
        0x09, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00, 0x00, // Word 8: graffiti ptr -> Word 11 (len=5)
        0x09, 0x00, 0x00, 0x00, 0x12, 0x01, 0x00, 0x00, // Word 9: minerVouts ptr -> Word 12 (len=34)
        0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x02, 0x01, // Word 10: minerExtranonce (8 bytes)
        0x61, 0x78, 0x65, 0x30, 0x31, 0x00, 0x00, 0x00, // Word 11: graffiti "axe01"
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 12: 362500000 sats
        0x19, 0x76, 0xa9, 0x14, 0x11, 0x11, 0x11, 0x11, // Word 13: scriptPubKey len + prefix
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, // Word 14
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, // Word 15
        0x88, 0xac, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00  // Word 16
    };

    uint8_t buf[256] __attribute__((aligned(8)));
    size_t len = stratum_local_encode_submit_share(&share, buf, sizeof(buf));
    TEST_ASSERT_EQUAL(sizeof(golden_submit), len);
    TEST_ASSERT_EQUAL_MEMORY(golden_submit, buf, sizeof(golden_submit));
}

TEST_CASE("stratum_local coinbase weight includes the witness reserved value", "[stratum_local]")
{
    TEST_ASSERT_EQUAL_UINT32(400, stratum_local_coinbase_weight(91));
    TEST_ASSERT_EQUAL_UINT32(2436, stratum_local_coinbase_weight(600));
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
    // Canonical SetTarget frame matching test-vectors.md (Test Vector 7: 80 bytes, 10 words)
    static const uint8_t target_frame[80] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 9)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 5
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 3: ptr to SetTarget (data=1, ptr=1)
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 4: targetId = 1
        0x01, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 5: Data ptr to target
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 6: target[0..7]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 7: target[8..15]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 8: target[16..23]
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00  // Word 9: target[24..31]
    };

    stratum_local_msg_type_t type = stratum_local_get_msg_type(target_frame, sizeof(target_frame));
    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SET_TARGET, type);

    stratum_local_set_target_t target;
    esp_err_t err = stratum_local_decode_set_target(target_frame, sizeof(target_frame), &target);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT8(1, target.target_id);
    TEST_ASSERT_EQUAL_HEX8(0x01, target.target[30]);
}

TEST_CASE("stratum_local decode set target rejects invalid length", "[stratum_local]")
{
    // Frame where target Data list is 31 bytes instead of 32
    static const uint8_t target_invalid[80] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, // Word 0: Stream Header
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root ptr
        0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 5
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 3: ptr to SetTarget (data=1, ptr=1)
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 4: targetId = 1
        0x01, 0x00, 0x00, 0x00, 0xfa, 0x00, 0x00, 0x00, // Word 5: Data ptr to target (len=31: 31 << 3 | 2 = 0xfa)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00
    };

    stratum_local_set_target_t target;
    esp_err_t err = stratum_local_decode_set_target(target_invalid, sizeof(target_invalid), &target);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, err);
}

TEST_CASE("stratum_local end-to-end delegated mode cryptographic derivation", "[stratum_local]")
{
    // BIP Test Vector 8.1: Delegated Mode (TV2 + TV3 + TV4)
    // Legacy Coinbase: 110 bytes
    static const uint8_t golden_coinbase[110] = {
        0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xff, 0xff, 0xff, 0xff, 0x0c, 0x03, 0x20, 0xa1, 0x07, 0x01, 0x02,
        0x03, 0x04, 0x00, 0x00, 0x02, 0x01, 0xff, 0xff, 0xff, 0xff, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x26, 0x6a, 0x24, 0xaa, 0x21,
        0xa9, 0xed, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00
    };

    // Calculate coinbase Leaf 0 hash
    uint8_t leaf0[32];
    bool hash_ok = calculate_coinbase_tx_hash_bin(golden_coinbase, sizeof(golden_coinbase),
                                                  NULL, 0, NULL, 0, NULL, 0, leaf0);
    TEST_ASSERT_TRUE(hash_ok);

    // Leaf 0 hash expected: 641143571b664ca85bffad0dcfd3284e915c58ba2e5fbfd2952c323971da4a72
    static const uint8_t expected_leaf0[32] = {
        0x64, 0x11, 0x43, 0x57, 0x1b, 0x66, 0x4c, 0xa8, 0x5b, 0xff, 0xad, 0x0d,
        0xcf, 0xd3, 0x28, 0x4e, 0x91, 0x5c, 0x58, 0xba, 0x2e, 0x5f, 0xbf, 0xd2,
        0x95, 0x2c, 0x32, 0x39, 0x71, 0xda, 0x4a, 0x72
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

    // Merkle root expected: ae80ac13ee0de483b2927262519c827b4b2acb45afddf2959e087cd133a47754
    static const uint8_t expected_root[32] = {
        0xae, 0x80, 0xac, 0x13, 0xee, 0x0d, 0xe4, 0x83, 0xb2, 0x92, 0x72, 0x62,
        0x51, 0x9c, 0x82, 0x7b, 0x4b, 0x2a, 0xcb, 0x45, 0xaf, 0xdd, 0xf2, 0x95,
        0x9e, 0x08, 0x7c, 0xd1, 0x33, 0xa4, 0x77, 0x54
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

    // PoW hash expected: c40b7dbe75184d84d651954f394b4e4d59536295fbebe7bc51566b8c0f383c35
    static const uint8_t expected_pow[32] = {
        0xc4, 0x0b, 0x7d, 0xbe, 0x75, 0x18, 0x4d, 0x84, 0xd6, 0x51, 0x95, 0x4f,
        0x39, 0x4b, 0x4e, 0x4d, 0x59, 0x53, 0x62, 0x95, 0xfb, 0xeb, 0xe7, 0xbc,
        0x51, 0x56, 0x6b, 0x8c, 0x0f, 0x38, 0x3c, 0x35
    };
    TEST_ASSERT_EQUAL_MEMORY(expected_pow, header_pow, 32);
}

TEST_CASE("stratum_local end-to-end autonomous mode cryptographic derivation", "[stratum_local]")
{
    // BIP Test Vector 8.2: Autonomous / Solo Mode (TV2 + TV3 + TV5)
    // Legacy Coinbase: 149 bytes
    static const uint8_t golden_coinbase[149] = {
        0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0xff, 0xff, 0xff, 0xff, 0x11, 0x03, 0x20, 0xa1, 0x07, 0x01, 0x02,
        0x03, 0x04, 0x00, 0x00, 0x02, 0x01, 0x61, 0x78, 0x65, 0x30, 0x31, 0xff,
        0xff, 0xff, 0xff, 0x02, 0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00,
        0x19, 0x76, 0xa9, 0x14, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
        0x88, 0xac, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x26, 0x6a,
        0x24, 0xaa, 0x21, 0xa9, 0xed, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00
    };

    uint8_t leaf0[32];
    bool hash_ok = calculate_coinbase_tx_hash_bin(golden_coinbase, sizeof(golden_coinbase),
                                                  NULL, 0, NULL, 0, NULL, 0, leaf0);
    TEST_ASSERT_TRUE(hash_ok);

    // Leaf 0 hash expected: 9393d245fb23be3cb99c74db5db814fb08e28b457dc3d0cb9527212e6172103e
    static const uint8_t expected_leaf0[32] = {
        0x93, 0x93, 0xd2, 0x45, 0xfb, 0x23, 0xbe, 0x3c, 0xb9, 0x9c, 0x74, 0xdb,
        0x5d, 0xb8, 0x14, 0xfb, 0x08, 0xe2, 0x8b, 0x45, 0x7d, 0xc3, 0xd0, 0xcb,
        0x95, 0x27, 0x21, 0x2e, 0x61, 0x72, 0x10, 0x3e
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

    // Merkle root expected: d1785c1a68298016ad7ea625375ce40af52d0305d85fee6f15b51003652e2144
    static const uint8_t expected_root[32] = {
        0xd1, 0x78, 0x5c, 0x1a, 0x68, 0x29, 0x80, 0x16, 0xad, 0x7e, 0xa6, 0x25,
        0x37, 0x5c, 0xe4, 0x0a, 0xf5, 0x2d, 0x03, 0x05, 0xd8, 0x5f, 0xee, 0x6f,
        0x15, 0xb5, 0x10, 0x03, 0x65, 0x2e, 0x21, 0x44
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

    // PoW hash expected: c229f10fbd5cf8cb78a03495a7051c74d624811946abf6df203a713f2a512be0
    static const uint8_t expected_pow[32] = {
        0xc2, 0x29, 0xf1, 0x0f, 0xbd, 0x5c, 0xf8, 0xcb, 0x78, 0xa0, 0x34, 0x95,
        0xa7, 0x05, 0x1c, 0x74, 0xd6, 0x24, 0x81, 0x19, 0x46, 0xab, 0xf6, 0xdf,
        0x20, 0x3a, 0x71, 0x3f, 0x2a, 0x51, 0x2b, 0xe0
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

TEST_CASE("capnp_wire text resolution", "[stratum_local]")
{
    // Word 0: null pointer
    // Word 1: Text list pointer -> Word 2 (offset = 2 - (1 + 1) = 0, len=6: "hello\0")
    // Word 2: "hello\0"
    uint64_t words[3] __attribute__((aligned(8))) = {
        0,
        capnp_make_list_ptr(0, CAPNP_ELEM_SIZE_1BYTE, 6),
        0
    };
    memcpy(&words[2], "hello\0", 6);

    char out[16] = {0};

    // Resolving null text pointer -> empty string
    TEST_ASSERT_TRUE(capnp_resolve_text(words, 3, 0, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("", out);

    // Resolving valid text pointer -> "hello"
    TEST_ASSERT_TRUE(capnp_resolve_text(words, 3, 1, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("hello", out);

    // Resolving text pointer with small buffer capacity -> truncated safely
    char small_out[4] = {0};
    TEST_ASSERT_TRUE(capnp_resolve_text(words, 3, 1, small_out, sizeof(small_out)));
    TEST_ASSERT_EQUAL_STRING("hel", small_out);
}

TEST_CASE("capnp_wire struct and data resolution helpers", "[stratum_local]")
{
    // Word 0: struct pointer -> Word 1 (data=2, ptr=1, offset=0)
    // Word 1: Data word 0
    // Word 2: Data word 1
    // Word 3: Pointer word 0 -> Data list at Word 4 (len=4)
    // Word 4: 0x01, 0x02, 0x03, 0x04
    uint64_t words[5] __attribute__((aligned(8))) = {
        capnp_make_struct_ptr(0, 2, 1),
        0x11223344,
        0x55667788,
        capnp_make_list_ptr(0, CAPNP_ELEM_SIZE_1BYTE, 4),
        0
    };
    static const uint8_t payload[4] = {0x01, 0x02, 0x03, 0x04};
    memcpy(&words[4], payload, 4);

    // 1. Test capnp_resolve_struct
    size_t data_idx = 0;
    size_t ptr_base = 0;
    uint16_t ptr_words = 0;
    TEST_ASSERT_TRUE(capnp_resolve_struct(words, 5, 0, 2, 1, &data_idx, &ptr_base, &ptr_words));
    TEST_ASSERT_EQUAL(1, data_idx);
    TEST_ASSERT_EQUAL(3, ptr_base);
    TEST_ASSERT_EQUAL(1, ptr_words);

    // Rejects struct when min data words not satisfied
    TEST_ASSERT_FALSE(capnp_resolve_struct(words, 5, 0, 3, 1, &data_idx, &ptr_base, NULL));
    // Rejects struct when min ptr words not satisfied
    TEST_ASSERT_FALSE(capnp_resolve_struct(words, 5, 0, 2, 2, &data_idx, &ptr_base, NULL));

    // 2. Test capnp_resolve_data_exact
    const uint8_t *exact_data = NULL;
    TEST_ASSERT_TRUE(capnp_resolve_data_exact(words, 5, 3, 4, &exact_data));
    TEST_ASSERT_EQUAL_MEMORY(payload, exact_data, 4);
    // Fails on length mismatch
    TEST_ASSERT_FALSE(capnp_resolve_data_exact(words, 5, 3, 5, &exact_data));

    // 3. Test capnp_resolve_data_copy
    uint8_t copy_buf[8] = {0};
    size_t copied_len = 0;
    TEST_ASSERT_TRUE(capnp_resolve_data_copy(words, 5, 3, copy_buf, sizeof(copy_buf), &copied_len));
    TEST_ASSERT_EQUAL(4, copied_len);
    TEST_ASSERT_EQUAL_MEMORY(payload, copy_buf, 4);
    // Fails when buf_cap is smaller than data
    TEST_ASSERT_FALSE(capnp_resolve_data_copy(words, 5, 3, copy_buf, 2, &copied_len));
}

TEST_CASE("capnp_wire data and text appending helpers", "[stratum_local]")
{
    uint64_t words[8] __attribute__((aligned(8))) = {0};
    size_t cur_word = 3;

    // Word 0: null pointer (ptr_idx = 0)
    TEST_ASSERT_TRUE(capnp_append_data(words, 8, 0, &cur_word, NULL, 0));
    uint64_t zero_word = 0;
    TEST_ASSERT_EQUAL_MEMORY(&zero_word, &words[0], sizeof(uint64_t));
    TEST_ASSERT_EQUAL(3, cur_word);

    // Word 1: append 4 bytes of data at words[3]
    static const uint8_t test_data[4] = {0xaa, 0xbb, 0xcc, 0xdd};
    TEST_ASSERT_TRUE(capnp_append_data(words, 8, 1, &cur_word, test_data, 4));
    // Offset from Word 1 to Word 3: 3 - (1 + 1) = 1
    uint64_t expected_w1 = capnp_make_list_ptr(1, CAPNP_ELEM_SIZE_1BYTE, 4);
    TEST_ASSERT_EQUAL_MEMORY(&expected_w1, &words[1], sizeof(uint64_t));
    TEST_ASSERT_EQUAL_MEMORY(test_data, &words[3], 4);
    TEST_ASSERT_EQUAL(4, cur_word); // (4 + 7)/8 = 1 word consumed

    // Word 2: append text "hello" (6 bytes including \0) at words[4]
    TEST_ASSERT_TRUE(capnp_append_text(words, 8, 2, &cur_word, "hello"));
    // Offset from Word 2 to Word 4: 4 - (2 + 1) = 1
    uint64_t expected_w2 = capnp_make_list_ptr(1, CAPNP_ELEM_SIZE_1BYTE, 6);
    TEST_ASSERT_EQUAL_MEMORY(&expected_w2, &words[2], sizeof(uint64_t));
    TEST_ASSERT_EQUAL_STRING("hello", (const char *)&words[4]);
    TEST_ASSERT_EQUAL(5, cur_word);

    // Verify resolving back using capnp_resolve_data_exact and capnp_resolve_text
    const uint8_t *resolved_data = NULL;
    TEST_ASSERT_TRUE(capnp_resolve_data_exact(words, 8, 1, 4, &resolved_data));
    TEST_ASSERT_EQUAL_MEMORY(test_data, resolved_data, 4);

    char resolved_text[16] = {0};
    TEST_ASSERT_TRUE(capnp_resolve_text(words, 8, 2, resolved_text, sizeof(resolved_text)));
    TEST_ASSERT_EQUAL_STRING("hello", resolved_text);

    // Buffer overflow check: attempting to append 32 bytes (4 words) when only 3 words remain (5 + 4 > 8)
    uint8_t large_data[32] = {0};
    TEST_ASSERT_FALSE(capnp_append_data(words, 8, 0, &cur_word, large_data, 32));
}



TEST_CASE("stratum_local decode mining job closed mode and template graffiti", "[stratum_local]")
{
    // MiningJob with scriptSigLen = 16 and templateGraffiti = "/Ocean/" (7 bytes)
    static const uint8_t job_frame[304] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x25, 0x00, 0x00, 0x00, // Word 0: Stream Header (seg0_words = 37)
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, // Word 1: Root pointer
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 2: disc = 2 (miningJob)
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x06, 0x00, // Word 3: ptr to MiningJob (data=8, ptr=6)
        0x66, 0x00, 0x00, 0x00, 0x00, 0xe0, 0xff, 0x1f, // Word 4: jobId = 102, versionRollingMask
        0x02, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, // Word 5: coinbaseVersion = 2, coinbaseSequence = 0xFFFFFFFF
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, // Word 6: coinbaseLockTime = 0, templateVoutCount = 1, txCount = 4
        0x00, 0x00, 0x00, 0x20, 0x00, 0xf1, 0x53, 0x65, // Word 7: version, ntime
        0x97, 0x8a, 0x05, 0x17, 0x40, 0xd1, 0x0c, 0x00, // Word 8: nbits, height
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 9: totalSats
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 10: unallocatedSats = 0
        0x40, 0x1f, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, // Word 11: weightBudget=8000, graffitiBudget=0, scriptSigLen=16
        0x15, 0x00, 0x00, 0x00, 0x22, 0x00, 0x00, 0x00, // Word 12: scriptSigHead ptr -> Word 18 (len=4)
        0x15, 0x00, 0x00, 0x00, 0x3a, 0x00, 0x00, 0x00, // Word 13: templateGraffiti ptr -> Word 19 (len=7)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 14: scriptSigTail null
        0x11, 0x00, 0x00, 0x00, 0x7a, 0x01, 0x00, 0x00, // Word 15: templateVouts ptr -> Word 20 (offset=4, len=47)
        0x25, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00, // Word 16: merklePath ptr -> Word 26 (offset=9, len=64)
        0x41, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, // Word 17: prevHash ptr -> Word 34 (offset=16, len=32)
        0x03, 0x20, 0xa1, 0x07, 0x00, 0x00, 0x00, 0x00, // Word 18: scriptSigHead (4 bytes)
        0x2f, 0x4f, 0x63, 0x65, 0x61, 0x6e, 0x2f, 0x00, // Word 19: templateGraffiti "/Ocean/" (7 bytes + 1 pad)
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00, // Word 20: templateVouts bytes 0..7 (362500000 sats)
        0x26, 0x6a, 0x24, 0xaa, 0x21, 0xa9, 0xed, 0x00, // Word 21: templateVouts bytes 8..15
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 22
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 23
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 24
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Word 25: templateVouts bytes 40..46
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, // Word 26..33: merklePath
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xab, 0x94, 0x84, 0x91, 0x07, 0x12, 0x65, 0xad, // Word 34..37: prevHash
        0x55, 0x23, 0x51, 0xd0, 0xad, 0x62, 0x57, 0x45,
        0x66, 0x8d, 0xa5, 0x4b, 0x01, 0x72, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(job_frame, sizeof(job_frame), &job);
    TEST_ASSERT_EQUAL(ESP_OK, err);
    TEST_ASSERT_EQUAL_UINT32(102, job.job_id);
    TEST_ASSERT_EQUAL_UINT8(16, job.script_sig_len);
    TEST_ASSERT_EQUAL_UINT8(0, job.graffiti_budget);
    TEST_ASSERT_NOT_NULL(job.template_graffiti);
    TEST_ASSERT_EQUAL(7, job.template_graffiti_len);
    TEST_ASSERT_EQUAL_MEMORY("/Ocean/", job.template_graffiti, 7);
}

TEST_CASE("stratum_local decode register response rejects sessionExtranonce over 8 bytes", "[stratum_local]")
{
    uint64_t words[13] __attribute__((aligned(8))) = {0};
    words[0] = capnp_make_single_segment_header(12);
    words[1] = capnp_make_struct_ptr(0, 1, 1);
    words[2] = STRATUM_LOCAL_MSG_REGISTER_RESPONSE;
    words[3] = capnp_make_struct_ptr(0, 1, 4);
    words[4] = ((uint64_t)0xd9b4bef9U << 32); // status=0 (accepted), networkMagic
    size_t cur = 9;
    static const uint8_t en_too_long[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    TEST_ASSERT_TRUE(capnp_append_text(words, 13, 5, &cur, "node"));
    TEST_ASSERT_TRUE(capnp_append_text(words, 13, 6, &cur, "sl"));
    TEST_ASSERT_TRUE(capnp_append_data(words, 13, 7, &cur, en_too_long, sizeof(en_too_long)));

    stratum_local_register_resp_t resp;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      stratum_local_decode_register_response((const uint8_t *)words, sizeof(words), &resp));
}

TEST_CASE("stratum_local decode mining job enforces spec validation bounds", "[stratum_local]")
{
    static const uint8_t valid_frame[296] __attribute__((aligned(8))) = {
        0x00, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x06, 0x00,
        0x65, 0x00, 0x00, 0x00, 0xe0, 0xff, 0xff, 0x1f,
        0x02, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x20, 0x00, 0xf1, 0x53, 0x65,
        0x97, 0x8a, 0x05, 0x17, 0x40, 0xd1, 0x0c, 0x00,
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00,
        0xa0, 0x4f, 0x9b, 0x15, 0x00, 0x00, 0x00, 0x00,
        0x40, 0x1f, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00,
        0x15, 0x00, 0x00, 0x00, 0x3a, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x0d, 0x00, 0x00, 0x00, 0x7a, 0x01, 0x00, 0x00,
        0x21, 0x00, 0x00, 0x00, 0x02, 0x02, 0x00, 0x00,
        0x3d, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00,
        0x03, 0x20, 0xa1, 0x07, 0x53, 0x4c, 0xff, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x26, 0x6a, 0x24, 0xaa, 0x21, 0xa9, 0xed, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb, 0xbb,
        0xab, 0x94, 0x84, 0x91, 0x07, 0x12, 0x65, 0xad,
        0x55, 0x23, 0x51, 0xd0, 0xad, 0x62, 0x57, 0x45,
        0x66, 0x8d, 0xa5, 0x4b, 0x01, 0x72, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };

    uint8_t buf[sizeof(valid_frame)] __attribute__((aligned(8)));
    stratum_local_job_t job;

    // 1. Invalid scriptSigLen == 1 and == 101 (Word 11 byte 5 = offset 93)
    memcpy(buf, valid_frame, sizeof(valid_frame));
    buf[93] = 1;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));
    buf[93] = 101;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));

    // 2. txCount == 0 and txCount / merklePath depth mismatch (Word 6 bytes 6..7 = offset 54..55)
    memcpy(buf, valid_frame, sizeof(valid_frame));
    buf[54] = 0; buf[55] = 0;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));
    buf[54] = 5; buf[55] = 0; // ceil(log2(5)) = 3 != 2 branches
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));

    // 3. Reward balance mismatch: unallocatedSats + sum(templateVouts) != totalSats (Word 10 = offset 80)
    memcpy(buf, valid_frame, sizeof(valid_frame));
    buf[80] ^= 0x01;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));

    // 4. Malformed templateVouts: templateVoutCount mismatch (Word 6 bytes 4..5 = offset 52..53)
    memcpy(buf, valid_frame, sizeof(valid_frame));
    buf[52] = 2;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));

    // 5. Out-of-bounds scriptSigHead pointer (Word 12 = offset 96)
    memcpy(buf, valid_frame, sizeof(valid_frame));
    uint64_t bad_ptr = capnp_make_list_ptr(500, CAPNP_ELEM_SIZE_1BYTE, 4);
    memcpy(buf + 96, &bad_ptr, sizeof(bad_ptr));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, stratum_local_decode_job(buf, sizeof(buf), &job));
}

TEST_CASE("capnp_wire rejects segment word count overflow and non-word-aligned lengths", "[stratum_local]")
{
    uint64_t hdr[2] __attribute__((aligned(8))) = {0};
    size_t seg_words = 0;

    // seg_words = 0xFFFFFFFF would overflow (seg_words + 1) * 8 to 0 on 32-bit platforms
    hdr[0] = capnp_make_single_segment_header(0xFFFFFFFFU);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      capnp_parse_single_segment_header((const uint8_t *)hdr, sizeof(hdr), &seg_words));

    // seg_words = 0x20000000 would overflow * 8 on 32-bit platforms
    hdr[0] = capnp_make_single_segment_header(0x20000000U);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      capnp_parse_single_segment_header((const uint8_t *)hdr, sizeof(hdr), &seg_words));

    // seg_words = 0 is empty segment
    hdr[0] = capnp_make_single_segment_header(0);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      capnp_parse_single_segment_header((const uint8_t *)hdr, sizeof(hdr), &seg_words));

    // Non-8-byte-multiple payload length
    hdr[0] = capnp_make_single_segment_header(1);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      capnp_parse_single_segment_header((const uint8_t *)hdr, 12, &seg_words));
}

TEST_CASE("stratum_local skips unknown root envelope data words per schema evolution", "[stratum_local]")
{
    // StratumMessage with 2 data words (extra future data word at Word 3) and 1 pointer word (Word 4 -> SetTarget)
    uint64_t words[10] __attribute__((aligned(8))) = {0};
    words[0] = capnp_make_single_segment_header(9);
    words[1] = capnp_make_struct_ptr(0, 2, 1); // data=2, ptr=1
    words[2] = STRATUM_LOCAL_MSG_SET_TARGET;   // disc = 5
    words[3] = 0xDEADBEEF12345678ULL;          // unknown future data word
    words[4] = capnp_make_struct_ptr(0, 0, 1); // SetTarget struct (data=0, ptr=1) at Word 5
    words[5] = capnp_make_list_ptr(0, CAPNP_ELEM_SIZE_1BYTE, 32); // target bytes at Words 6..9
    ((uint8_t *)&words[9])[6] = 0x42;

    TEST_ASSERT_EQUAL(STRATUM_LOCAL_MSG_SET_TARGET,
                      stratum_local_get_msg_type((const uint8_t *)words, sizeof(words)));

    stratum_local_set_target_t target;
    TEST_ASSERT_EQUAL(ESP_OK,
                      stratum_local_decode_set_target((const uint8_t *)words, sizeof(words), &target));
    TEST_ASSERT_EQUAL_UINT8(0, target.target_id);
    TEST_ASSERT_EQUAL_HEX8(0x42, target.target[30]);
}

TEST_CASE("stratum_local decodes large >64 KiB MiningJob with thousands of payout outputs", "[stratum_local]")
{
    const uint16_t num_vouts = 2500;
    const uint64_t sats_each = 100000ULL;
    // P2WPKH output: 8B value + 1B scriptLen(22) + 22B scriptPubKey = 31 bytes each (77,500 bytes total)
    const size_t vout_size = 31;
    const size_t vouts_len = (size_t)num_vouts * vout_size;
    const uint8_t scriptsig_head[4] = {0x03, 0x10, 0x20, 0x0d};
    const uint8_t prev_hash[32] = {0x11};

    size_t head_words = (sizeof(scriptsig_head) + 7) / 8;
    size_t vouts_words = (vouts_len + 7) / 8;
    size_t prev_words = 4;
    // Header(1) + RootPtr(1) + Disc(1) + JobPtr(1) + Data(8) + Ptrs(6) = 18 words
    size_t total_words = 18 + head_words + vouts_words + prev_words;
    size_t frame_len = total_words * 8;
    TEST_ASSERT_GREATER_THAN(65536, frame_len);
    TEST_ASSERT_LESS_OR_EQUAL(CAPNP_MAX_FRAME_SIZE, frame_len);

    uint64_t *words = heap_caps_aligned_calloc(8, total_words, sizeof(uint64_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!words) {
        words = heap_caps_aligned_calloc(8, total_words, sizeof(uint64_t), MALLOC_CAP_8BIT);
    }
    TEST_ASSERT_NOT_NULL(words);

    uint8_t *vouts_buf = heap_caps_malloc(vouts_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!vouts_buf) {
        vouts_buf = malloc(vouts_len);
    }
    TEST_ASSERT_NOT_NULL(vouts_buf);

    for (uint32_t i = 0; i < num_vouts; i++) {
        uint8_t *p = vouts_buf + (size_t)i * vout_size;
        uint64_t val = sats_each;
        memcpy(p, &val, 8);
        p[8] = 22;
        p[9] = 0x00;
        p[10] = 0x14;
        memset(p + 11, (uint8_t)(i & 0xFF), 20);
    }

    words[0] = capnp_make_single_segment_header((uint32_t)(total_words - 1));
    words[1] = capnp_make_struct_ptr(0, 1, 1);
    words[2] = STRATUM_LOCAL_MSG_MINING_JOB;
    words[3] = capnp_make_struct_ptr(0, 8, 6);

    uint8_t *d = (uint8_t *)&words[4];
    uint32_t job_id = 42, cb_ver = 2, cb_seq = 0xFFFFFFFFU, cb_lock = 0;
    uint16_t vout_cnt = num_vouts, tx_cnt = 1;
    uint32_t ver = 0x20000000U, ntime = 1700000000U, nbits = 0x1d00ffffU, height = 860176;
    uint64_t total_sats = (uint64_t)num_vouts * sats_each;
    uint64_t unalloc_sats = 0;
    uint32_t cb_budget = 2000;
    memcpy(d + 0, &job_id, 4);
    memcpy(d + 8, &cb_ver, 4);
    memcpy(d + 12, &cb_seq, 4);
    memcpy(d + 16, &cb_lock, 4);
    memcpy(d + 20, &vout_cnt, 2);
    memcpy(d + 22, &tx_cnt, 2);
    memcpy(d + 24, &ver, 4);
    memcpy(d + 28, &ntime, 4);
    memcpy(d + 32, &nbits, 4);
    memcpy(d + 36, &height, 4);
    memcpy(d + 40, &total_sats, 8);
    memcpy(d + 48, &unalloc_sats, 8);
    memcpy(d + 56, &cb_budget, 4);

    size_t cur_word = 18;
    TEST_ASSERT_TRUE(capnp_append_data(words, total_words, 12, &cur_word, scriptsig_head, sizeof(scriptsig_head)));
    TEST_ASSERT_TRUE(capnp_append_data(words, total_words, 15, &cur_word, vouts_buf, vouts_len));
    TEST_ASSERT_TRUE(capnp_append_data(words, total_words, 17, &cur_word, prev_hash, sizeof(prev_hash)));

    stratum_local_job_t decoded;
    TEST_ASSERT_EQUAL(ESP_OK, stratum_local_decode_job((const uint8_t *)words, frame_len, &decoded));
    TEST_ASSERT_EQUAL_UINT16(num_vouts, decoded.template_vout_count);
    TEST_ASSERT_EQUAL_UINT32(vouts_len, decoded.template_vouts_len);

    // Verify shared miner_job_resize_coinbase_suffix + coinbase_process_miner_job handle >64 KiB suffix
    miner_job_t mjob = {0};
    uint8_t prefix[64] = {0};
    size_t pfx_off = 0;
    memcpy(prefix + pfx_off, &cb_ver, 4); pfx_off += 4;
    prefix[pfx_off++] = 0x01;
    pfx_off += 32;
    uint32_t prev_n = 0xFFFFFFFFU;
    memcpy(prefix + pfx_off, &prev_n, 4); pfx_off += 4;
    prefix[pfx_off++] = (uint8_t)(sizeof(scriptsig_head) + 5); // head + 1B en1 + 4B en2
    memcpy(prefix + pfx_off, scriptsig_head, sizeof(scriptsig_head)); pfx_off += sizeof(scriptsig_head);

    mjob.type = JOB_TYPE_LOCAL;
    mjob.version = ver;
    mjob.extranonce1_len = 1;
    mjob.extranonce2_len = 4;
    mjob.coinbase_prefix = prefix;
    mjob.coinbase_prefix_len = (uint16_t)pfx_off;

    size_t sfx_len = 4 + 3 + vouts_len + 4; // nSeq + 3B CompactSize(2500) + vouts + nLockTime
    TEST_ASSERT_TRUE(miner_job_resize_coinbase_suffix(&mjob, sfx_len));
    size_t sfx_off = 0;
    memcpy(mjob.coinbase_suffix + sfx_off, &cb_seq, 4); sfx_off += 4;
    mjob.coinbase_suffix[sfx_off++] = 0xFD;
    mjob.coinbase_suffix[sfx_off++] = (uint8_t)(num_vouts & 0xFF);
    mjob.coinbase_suffix[sfx_off++] = (uint8_t)((num_vouts >> 8) & 0xFF);
    memcpy(mjob.coinbase_suffix + sfx_off, decoded.template_vouts, decoded.template_vouts_len);
    sfx_off += decoded.template_vouts_len;
    memcpy(mjob.coinbase_suffix + sfx_off, &cb_lock, 4); sfx_off += 4;
    mjob.coinbase_suffix_len = (uint32_t)sfx_off;

    mining_notification_result_t res = {0};
    TEST_ASSERT_EQUAL(ESP_OK, coinbase_process_miner_job(&mjob, NULL, true, &res));
    TEST_ASSERT_EQUAL_INT(num_vouts, res.total_output_count);
    TEST_ASSERT_TRUE(res.total_value_satoshis == total_sats);
    TEST_ASSERT_EQUAL_INT(MAX_COINBASE_TX_OUTPUTS, res.output_count);
    TEST_ASSERT_EQUAL_INT(num_vouts - MAX_COINBASE_TX_OUTPUTS, res.others_count);

    // Verify oversized frame (> 1 MiB) is rejected
    size_t seg_words_out = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      capnp_parse_single_segment_header((const uint8_t *)words, CAPNP_MAX_FRAME_SIZE + 8, &seg_words_out));

    free(mjob.coinbase_suffix);
    free(vouts_buf);
    free(words);
}
