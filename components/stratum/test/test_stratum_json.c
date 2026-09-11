#include "unity.h"
#include "stratum_api.h"
#include "stratum_rx_stream.h"
#include <string.h>
#include <sys/param.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "coinbase_decoder.h"
#include "mining.h"
#include "utils.h"

static StratumApiV1Message stratum_api_v1_message;
static StratumApiV1Message stratum_api_v1_message2;
static StratumApiV1Message stratum_api_v1_setup_message;
static StratumApiV1Message msg;
static miner_job_t s_test_job;

static bool test_parse(StratumApiV1Message *message, const char *stratum_json)
{
    if (!s_test_job.coinbase_prefix) {
        s_test_job.coinbase_prefix = calloc(1, MAX_COINBASE_PREFIX_LEN);
        TEST_ASSERT_NOT_NULL(s_test_job.coinbase_prefix);
    }
    return STRATUM_V1_parse(message, stratum_json, &s_test_job);
}
#define STRATUM_V1_parse test_parse

TEST_CASE("Parse stratum method", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));

    const char *json_string_standard = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                       "[\"1b4c3d9041\","
                                       "\"ef4b9a48c7986466de4adc002f7337a6e121bc43000376ea0000000000000000\","
                                       "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff4b03a5020cfabe6d6d379ae882651f6469f2ed6b8b40a4f9a4b41fd838a3ad6de8cba775f4e8f1d3080100000000000000\","
                                       "\"41903d4c1b2f736c7573682f0000000003ca890d27000000001976a9147c154ed1dc59609e3d26abb2df2ea3d587cd8c4188ac00000000000000002c6a4c2952534b424c4f434b3a4cb4cb2ddfc37c41baf5ef6b6b4899e3253a8f1dfc7e5dd68a5b5b27005014ef0000000000000000266a24aa21a9ed5caa249f1af9fbf71c986fea8e076ca34ae3514fb2f86400561b28c7b15949bf00000000\","
                                       "[\"ae23055e00f0f697cc3640124812d96d4fe8bdfa03484c1c638ce5a1c0e9aa81\",\"980fb87cb61021dd7afd314fcb0dabd096f3d56a7377f6f320684652e7410a21\",\"a52e9868343c55ce405be8971ff340f562ae9ab6353f07140d01666180e19b52\",\"7435bdfa004e603953b2ed39f118803934d9cf17b06d979ceb682f2251bafac2\",\"2a91f061a22d27cb8f44eea79938fb241ebeb359891aa907f05ffde7ed44e52e\",\"302401f80eb5e958155135e25200bb8ea181ad2d05e804a531c7314d86403cdc\",\"318ecb6161eb9b4cfd802bd730e2d36c167ddf102e70aa7b4158e2870dd47392\",\"1114332a9858e0cf84b2425bb1e59eaabf91dd102d114aa443d57fc1b3beb0c9\",\"f43f38095c810613ed795a44d9fab02ff25269706f454885db9be05cdf9c06e1\",\"3e2fc26b27fddc39668b59099cd9635761bb72ed92404204e12bdff08b16fb75\",\"463c19427286342120039a83218fa87ce45448e246895abac11fff0036076758\",\"03d287f655813e540ddb9c4e7aeb922478662b0f5d8e9d0cbd564b20146bab76\"],"
                                       "\"20000004\",\"1705c739\",\"64495522\",false]}";

    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string_standard));
    TEST_ASSERT_EQUAL(MINING_NOTIFY, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(s_test_job.clean_jobs);
}

TEST_CASE("Parse stratum mining.notify abandon work", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));

    const char *json_string_abandon_work_false = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                                 "[\"1b4c3d9041\","
                                                 "\"ef4b9a48c7986466de4adc002f7337a6e121bc43000376ea0000000000000000\","
                                                 "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff4b03a5020cfabe6d6d379ae882651f6469f2ed6b8b40a4f9a4b41fd838a3ad6de8cba775f4e8f1d3080100000000000000\","
                                                 "\"41903d4c1b2f736c7573682f0000000003ca890d27000000001976a9147c154ed1dc59609e3d26abb2df2ea3d587cd8c4188ac00000000000000002c6a4c2952534b424c4f434b3a4cb4cb2ddfc37c41baf5ef6b6b4899e3253a8f1dfc7e5dd68a5b5b27005014ef0000000000000000266a24aa21a9ed5caa249f1af9fbf71c986fea8e076ca34ae3514fb2f86400561b28c7b15949bf00000000\","
                                                 "[\"ae23055e00f0f697cc3640124812d96d4fe8bdfa03484c1c638ce5a1c0e9aa81\",\"980fb87cb61021dd7afd314fcb0dabd096f3d56a7377f6f320684652e7410a21\",\"a52e9868343c55ce405be8971ff340f562ae9ab6353f07140d01666180e19b52\",\"7435bdfa004e603953b2ed39f118803934d9cf17b06d979ceb682f2251bafac2\",\"2a91f061a22d27cb8f44eea79938fb241ebeb359891aa907f05ffde7ed44e52e\",\"302401f80eb5e958155135e25200bb8ea181ad2d05e804a531c7314d86403cdc\",\"318ecb6161eb9b4cfd802bd730e2d36c167ddf102e70aa7b4158e2870dd47392\",\"1114332a9858e0cf84b2425bb1e59eaabf91dd102d114aa443d57fc1b3beb0c9\",\"f43f38095c810613ed795a44d9fab02ff25269706f454885db9be05cdf9c06e1\",\"3e2fc26b27fddc39668b59099cd9635761bb72ed92404204e12bdff08b16fb75\",\"463c19427286342120039a83218fa87ce45448e246895abac11fff0036076758\",\"03d287f655813e540ddb9c4e7aeb922478662b0f5d8e9d0cbd564b20146bab76\"],"
                                                 "\"20000004\",\"1705c739\",\"64495522\",false]}";

    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string_abandon_work_false));
    TEST_ASSERT_EQUAL(MINING_NOTIFY, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(s_test_job.clean_jobs);

    const char *json_string_abandon_work = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                           "[\"1b4c3d9041\","
                                           "\"ef4b9a48c7986466de4adc002f7337a6e121bc43000376ea0000000000000000\","
                                           "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff4b03a5020cfabe6d6d379ae882651f6469f2ed6b8b40a4f9a4b41fd838a3ad6de8cba775f4e8f1d3080100000000000000\","
                                           "\"41903d4c1b2f736c7573682f0000000003ca890d27000000001976a9147c154ed1dc59609e3d26abb2df2ea3d587cd8c4188ac00000000000000002c6a4c2952534b424c4f434b3a4cb4cb2ddfc37c41baf5ef6b6b4899e3253a8f1dfc7e5dd68a5b5b27005014ef0000000000000000266a24aa21a9ed5caa249f1af9fbf71c986fea8e076ca34ae3514fb2f86400561b28c7b15949bf00000000\","
                                           "[\"ae23055e00f0f697cc3640124812d96d4fe8bdfa03484c1c638ce5a1c0e9aa81\",\"980fb87cb61021dd7afd314fcb0dabd096f3d56a7377f6f320684652e7410a21\",\"a52e9868343c55ce405be8971ff340f562ae9ab6353f07140d01666180e19b52\",\"7435bdfa004e603953b2ed39f118803934d9cf17b06d979ceb682f2251bafac2\",\"2a91f061a22d27cb8f44eea79938fb241ebeb359891aa907f05ffde7ed44e52e\",\"302401f80eb5e958155135e25200bb8ea181ad2d05e804a531c7314d86403cdc\",\"318ecb6161eb9b4cfd802bd730e2d36c167ddf102e70aa7b4158e2870dd47392\",\"1114332a9858e0cf84b2425bb1e59eaabf91dd102d114aa443d57fc1b3beb0c9\",\"f43f38095c810613ed795a44d9fab02ff25269706f454885db9be05cdf9c06e1\",\"3e2fc26b27fddc39668b59099cd9635761bb72ed92404204e12bdff08b16fb75\",\"463c19427286342120039a83218fa87ce45448e246895abac11fff0036076758\",\"03d287f655813e540ddb9c4e7aeb922478662b0f5d8e9d0cbd564b20146bab76\"],"
                                           "\"20000004\",\"1705c739\",\"64495522\",true]}";

    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string_abandon_work));
    TEST_ASSERT_EQUAL(MINING_NOTIFY, stratum_api_v1_message.method);
    TEST_ASSERT_TRUE(s_test_job.clean_jobs);

    const char *json_string_abandon_work_length_9 = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                                    "[\"1b4c3d9041\","
                                                    "\"ef4b9a48c7986466de4adc002f7337a6e121bc43000376ea0000000000000000\","
                                                    "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff4b03a5020cfabe6d6d379ae882651f6469f2ed6b8b40a4f9a4b41fd838a3ad6de8cba775f4e8f1d3080100000000000000\","
                                                    "\"41903d4c1b2f736c7573682f0000000003ca890d27000000001976a9147c154ed1dc59609e3d26abb2df2ea3d587cd8c4188ac00000000000000002c6a4c2952534b424c4f434b3a4cb4cb2ddfc37c41baf5ef6b6b4899e3253a8f1dfc7e5dd68a5b5b27005014ef0000000000000000266a24aa21a9ed5caa249f1af9fbf71c986fea8e076ca34ae3514fb2f86400561b28c7b15949bf00000000\","
                                                    "[\"ae23055e00f0f697cc3640124812d96d4fe8bdfa03484c1c638ce5a1c0e9aa81\",\"980fb87cb61021dd7afd314fcb0dabd096f3d56a7377f6f320684652e7410a21\",\"a52e9868343c55ce405be8971ff340f562ae9ab6353f07140d01666180e19b52\",\"7435bdfa004e603953b2ed39f118803934d9cf17b06d979ceb682f2251bafac2\",\"2a91f061a22d27cb8f44eea79938fb241ebeb359891aa907f05ffde7ed44e52e\",\"302401f80eb5e958155135e25200bb8ea181ad2d05e804a531c7314d86403cdc\",\"318ecb6161eb9b4cfd802bd730e2d36c167ddf102e70aa7b4158e2870dd47392\",\"1114332a9858e0cf84b2425bb1e59eaabf91dd102d114aa443d57fc1b3beb0c9\",\"f43f38095c810613ed795a44d9fab02ff25269706f454885db9be05cdf9c06e1\",\"3e2fc26b27fddc39668b59099cd9635761bb72ed92404204e12bdff08b16fb75\",\"463c19427286342120039a83218fa87ce45448e246895abac11fff0036076758\",\"03d287f655813e540ddb9c4e7aeb922478662b0f5d8e9d0cbd564b20146bab76\"],"
                                                    "\"20000004\",\"1705c739\",\"64495522\",\"64495522\",true]}";

    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string_abandon_work_length_9));
    TEST_ASSERT_EQUAL(MINING_NOTIFY, stratum_api_v1_message.method);
    TEST_ASSERT_TRUE(s_test_job.clean_jobs);
}

TEST_CASE("Parse stratum set_difficulty params", "[mining.set_difficulty]")
{
    const char *json_string = "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1638]}";
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(MINING_SET_DIFFICULTY, stratum_api_v1_message.method);
    TEST_ASSERT_EQUAL_DOUBLE(1638.0, stratum_api_v1_message.new_difficulty);
}

TEST_CASE("Parse stratum set_difficulty params with fractional", "[mining.set_difficulty]")
{
    const char *json_string = "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[100.5]}";
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(MINING_SET_DIFFICULTY, stratum_api_v1_message.method);
    TEST_ASSERT_EQUAL_DOUBLE(100.5, stratum_api_v1_message.new_difficulty);
}

TEST_CASE("Parse stratum notify params", "[mining.notify]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                              "[\"1d2e0c4d3d\","
                              "\"ef4b9a48c7986466de4adc002f7337a6e121bc43000376ea0000000000000000\","
                              "\"01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff4b03a5020cfabe6d6d379ae882651f6469f2ed6b8b40a4f9a4b41fd838a3ad6de8cba775f4e8f1d3080100000000000000\","
                              "\"41903d4c1b2f736c7573682f0000000003ca890d27000000001976a9147c154ed1dc59609e3d26abb2df2ea3d587cd8c4188ac00000000000000002c6a4c2952534b424c4f434b3a4cb4cb2ddfc37c41baf5ef6b6b4899e3253a8f1dfc7e5dd68a5b5b27005014ef0000000000000000266a24aa21a9ed5caa249f1af9fbf71c986fea8e076ca34ae3514fb2f86400561b28c7b15949bf00000000\","
                              "[\"ae23055e00f0f697cc3640124812d96d4fe8bdfa03484c1c638ce5a1c0e9aa81\",\"980fb87cb61021dd7afd314fcb0dabd096f3d56a7377f6f320684652e7410a21\",\"a52e9868343c55ce405be8971ff340f562ae9ab6353f07140d01666180e19b52\",\"7435bdfa004e603953b2ed39f118803934d9cf17b06d979ceb682f2251bafac2\",\"2a91f061a22d27cb8f44eea79938fb241ebeb359891aa907f05ffde7ed44e52e\",\"302401f80eb5e958155135e25200bb8ea181ad2d05e804a531c7314d86403cdc\",\"318ecb6161eb9b4cfd802bd730e2d36c167ddf102e70aa7b4158e2870dd47392\",\"1114332a9858e0cf84b2425bb1e59eaabf91dd102d114aa443d57fc1b3beb0c9\",\"f43f38095c810613ed795a44d9fab02ff25269706f454885db9be05cdf9c06e1\",\"3e2fc26b27fddc39668b59099cd9635761bb72ed92404204e12bdff08b16fb75\",\"463c19427286342120039a83218fa87ce45448e246895abac11fff0036076758\",\"03d287f655813e540ddb9c4e7aeb922478662b0f5d8e9d0cbd564b20146bab76\"],"
                              "\"20000004\",\"1705c739\",\"64495522\",false]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL_STRING("1d2e0c4d3d", s_test_job.job_id);
    TEST_ASSERT_EQUAL_UINT32(0x20000004, s_test_job.version);
    TEST_ASSERT_EQUAL_UINT32(0x1705c739, s_test_job.nbits);
    TEST_ASSERT_EQUAL_UINT32(0x64495522, s_test_job.ntime);
    TEST_ASSERT_EQUAL(12, s_test_job.merkle_path_count);
    TEST_ASSERT_EQUAL(JOB_TYPE_V1, s_test_job.type);
}

TEST_CASE("Test mining.subcribe result parsing", "[mining.subscribe]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char * json_string = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de05269\",8],\"id\":2,\"error\":null}";

    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL_STRING("4de05269", stratum_api_v1_message.extranonce_str);
    TEST_ASSERT_EQUAL_INT(8, stratum_api_v1_message.extranonce_2_len);
}

TEST_CASE("Parse stratum mining.subscribe result malformed", "[mining.subscribe]")
{
    // Only 2 array items — extranonce2_len is missing
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"result\":[[[\"mining.notify\",\"abc\"]],\"4de05269\"],\"id\":2,\"error\":null}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
}

TEST_CASE("Parse stratum mining.set_version_mask params", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":1,\"method\":\"mining.set_version_mask\",\"params\":[\"1fffe000\"]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(1, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(MINING_SET_VERSION_MASK, stratum_api_v1_message.method);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000, stratum_api_v1_message.version_mask);
}

TEST_CASE("Parse stratum result success", "[stratum]")
{
    memset(&stratum_api_v1_setup_message, 0, sizeof(stratum_api_v1_setup_message));
    const char* resp1 = "{\"id\":4,\"error\":null,\"result\":true}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_setup_message, resp1));
    TEST_ASSERT_EQUAL(4, stratum_api_v1_setup_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_setup_message.method);
    TEST_ASSERT_TRUE(stratum_api_v1_setup_message.response_success);

    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char* json_string = "{\"id\":5,\"error\":null,\"result\":true}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(5, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_TRUE(stratum_api_v1_message.response_success);
}

TEST_CASE("Parse stratum result success with large id", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":32769,\"error\":null,\"result\":true}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(32769, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_TRUE(stratum_api_v1_message.response_success);
}

TEST_CASE("Parse stratum result success with larger id", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":65536,\"error\":null,\"result\":true}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(65536, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_TRUE(stratum_api_v1_message.response_success);
}

TEST_CASE("Parse stratum result error", "[stratum]")
{
    memset(&stratum_api_v1_setup_message, 0, sizeof(stratum_api_v1_setup_message));
    const char* resp1 = "{\"id\":4,\"result\":null,\"error\":[21,\"Job not found\",\"\"]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_setup_message, resp1));
    TEST_ASSERT_EQUAL(4, stratum_api_v1_setup_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_setup_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_setup_message.response_success);
    TEST_ASSERT_EQUAL_STRING("Job not found", stratum_api_v1_setup_message.error_str);

    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char* json_string = "{\"id\":5,\"result\":null,\"error\":[21,\"Job not found\",\"\"]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(5, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_STRING("Job not found", stratum_api_v1_message.error_str);
}

TEST_CASE("Parse stratum result alternative error", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"reject-reason\":\"Above target 2\",\"result\":false,\"error\":null,\"id\":8}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(8, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_STRING("Above target 2", stratum_api_v1_message.error_str);
}

TEST_CASE("Parse stratum result with error string (Stale)", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"result\":false,\"error\":\"Stale\",\"id\":618}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(618, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_STRING("Stale", stratum_api_v1_message.error_str);
}

TEST_CASE("Parse stratum result with null result and error string", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"result\":null,\"error\":\"Stale\",\"id\":618}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(618, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_STRING("Stale", stratum_api_v1_message.error_str);
}

TEST_CASE("Parse stratum error array format", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":50,\"result\":null,\"error\":[21,\"Job not found\",\"\"]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(50, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_STRING("Job not found", stratum_api_v1_message.error_str);
}

TEST_CASE("Parse stratum error jsonrpc object with code", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":22,\"message\":\"duplicate share\",\"data\":null},\"id\":42}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(42, stratum_api_v1_message.message_id);
    TEST_ASSERT_EQUAL(STRATUM_RESULT, stratum_api_v1_message.method);
    TEST_ASSERT_FALSE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_STRING("duplicate share", stratum_api_v1_message.error_str);
}

TEST_CASE("Parse stratum invalid json or malformed parameters", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"mining.notify\",\"params\":[]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));

    memset(&stratum_api_v1_message2, 0, sizeof(stratum_api_v1_message2));
    const char *json_string2 = "invalid json";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&stratum_api_v1_message2, json_string2));
}

TEST_CASE("Parse stratum mining.set_extranonce params", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbeef\",8]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(MINING_SET_EXTRANONCE, stratum_api_v1_message.method);
    TEST_ASSERT_EQUAL_STRING("deadbeef", stratum_api_v1_message.extranonce_str);
    TEST_ASSERT_EQUAL_INT(8, stratum_api_v1_message.extranonce_2_len);
}

TEST_CASE("Parse stratum mining.set_extranonce invalid params", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
}

TEST_CASE("Parse stratum client.show_message", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"client.show_message\",\"params\":[\"Welcome to the pool!\"]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(CLIENT_SHOW_MESSAGE, stratum_api_v1_message.method);
    TEST_ASSERT_EQUAL_STRING("Welcome to the pool!", stratum_api_v1_message.show_message);
}

TEST_CASE("Parse stratum client.show_message invalid params", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"client.show_message\",\"params\":[]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
}

TEST_CASE("Parse stratum client.get_version", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":10,\"method\":\"client.get_version\",\"params\":[]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(CLIENT_GET_VERSION, stratum_api_v1_message.method);
    TEST_ASSERT_EQUAL_STRING("unknown", stratum_api_v1_message.version_string);
}

TEST_CASE("Parse stratum client.reconnect", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"client.reconnect\",\"params\":[]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(CLIENT_RECONNECT, stratum_api_v1_message.method);
}

TEST_CASE("Parse stratum mining.ping", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"mining.ping\",\"params\":[]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(MINING_PING, stratum_api_v1_message.method);
}

TEST_CASE("Parse stratum unknown method returns false", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":null,\"method\":\"mining.hashrate\",\"params\":[]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
}

TEST_CASE("Parse stratum configure result", "[stratum]")
{
    memset(&stratum_api_v1_message, 0, sizeof(stratum_api_v1_message));
    const char *json_string = "{\"id\":1,\"result\":{\"version-rolling\":true,\"version-rolling.mask\":\"1fffe000\"},\"error\":null}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&stratum_api_v1_message, json_string));
    TEST_ASSERT_EQUAL(STRATUM_RESULT_CONFIGURE, stratum_api_v1_message.method);
    TEST_ASSERT_TRUE(stratum_api_v1_message.response_success);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000, stratum_api_v1_message.version_mask);
}

TEST_CASE("Parse stratum set_difficulty rejects invalid values", "[mining.set_difficulty]")
{
    memset(&msg, 0, sizeof(msg));

    // Negative difficulty
    const char *json_neg = "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[-10.0]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_neg));

    // Zero difficulty
    const char *json_zero = "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.0]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_zero));

    // Extremely small / subnormal difficulty
    const char *json_tiny = "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[0.000001]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_tiny));

    // Extremely large difficulty (overflow)
    const char *json_huge = "{\"id\":null,\"method\":\"mining.set_difficulty\",\"params\":[1e20]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_huge));
}

TEST_CASE("Parse stratum mining.set_extranonce negative length clamped", "[stratum]")
{
    memset(&msg, 0, sizeof(msg));
    const char *json_neg_e2 = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbeef\",-1]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_neg_e2));
    TEST_ASSERT_EQUAL(MINING_SET_EXTRANONCE, msg.method);
    TEST_ASSERT_EQUAL_INT(0, msg.extranonce_2_len);

    const char *json_oversized_e2 = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbeef\",64]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_oversized_e2));
    TEST_ASSERT_EQUAL_INT(32, msg.extranonce_2_len);

    const char *json_huge_e2 = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbeef\",1000000000000]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_huge_e2));
    TEST_ASSERT_EQUAL_INT(32, msg.extranonce_2_len);

    const char *json_neghuge_e2 = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbeef\",-1000000000000]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_neghuge_e2));
    TEST_ASSERT_EQUAL_INT(0, msg.extranonce_2_len);

    // Non-integer float should be rejected
    const char *json_float_e2 = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbeef\",4.5]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_float_e2));

    // Odd hex string length should be rejected
    const char *json_odd_hex = "{\"id\":1,\"method\":\"mining.set_extranonce\",\"params\":[\"deadbee\",8]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_odd_hex));
}

TEST_CASE("Parse stratum mining.notify hardening", "[mining.notify]")
{
    memset(&msg, 0, sizeof(msg));

    // Short prev_hash (not 64 hex chars)
    const char *json_short_hash = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                  "[\"1\",\"deadbeef\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_short_hash));

    // Pre-genesis ntime (< 1231006505)
    const char *json_bad_ntime = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                 "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"00000001\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_bad_ntime));

    // Empty job_id
    const char *json_empty_job = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                 "[\"\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_empty_job));

    // Zero nbits
    const char *json_zero_nbits = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                  "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"00000000\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_zero_nbits));
}

TEST_CASE("Parse stratum notify type confusion", "[mining.notify]")
{
    memset(&msg, 0, sizeof(msg));

    // Integer job_id
    const char *json_int_job = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                               "[12345,\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_int_job));

    // Integer prev_hash
    const char *json_int_prevhash = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                    "[\"1\",123456789,\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_int_prevhash));

    // Integer coinbase_1
    const char *json_int_c1 = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                              "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",100,\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_int_c1));

    // Non-array merkle_branch (string)
    const char *json_str_merkle = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                  "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",\"invalid_merkle\",\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_str_merkle));

    // Merkle branch containing integers
    const char *json_int_in_merkle = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                     "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[12345],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_int_in_merkle));

    // Integer version
    const char *json_int_ver = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                               "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],536870912,\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_int_ver));
}

TEST_CASE("Parse stratum subscribe result extranonce negative size", "[mining.subscribe]")
{
    memset(&msg, 0, sizeof(msg));
    const char *json_sub_neg = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de05269\",-1],\"id\":2,\"error\":null}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_sub_neg));
    TEST_ASSERT_EQUAL_STRING("4de05269", msg.extranonce_str);
    TEST_ASSERT_EQUAL_INT(0, msg.extranonce_2_len);

    const char *json_sub_oversized = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de05269\",100],\"id\":2,\"error\":null}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_sub_oversized));
    TEST_ASSERT_EQUAL_INT(32, msg.extranonce_2_len);

    const char *json_sub_huge = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de05269\",1000000000000],\"id\":2,\"error\":null}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_sub_huge));
    TEST_ASSERT_EQUAL_INT(32, msg.extranonce_2_len);

    const char *json_sub_neghuge = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de05269\",-1000000000000],\"id\":2,\"error\":null}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_sub_neghuge));
    TEST_ASSERT_EQUAL_INT(0, msg.extranonce_2_len);

    // Non-integer float in subscribe result should be rejected
    const char *json_sub_float_e2 = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de05269\",4.5],\"id\":2,\"error\":null}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_sub_float_e2));

    // Odd length extranonce1 in subscribe result should be rejected
    const char *json_sub_odd_e1 = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"4de0526\",4],\"id\":2,\"error\":null}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_sub_odd_e1));

    // Oversized extranonce1 (> 64 hex chars) should be rejected
    const char *json_sub_huge_e1 = "{\"result\":[[[\"mining.notify\",\"695482c0\"]],\"00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff0011\",4],\"id\":2,\"error\":null}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_sub_huge_e1));
}

TEST_CASE("Parse stratum version mask BIP320 clamping", "[stratum]")
{
    memset(&msg, 0, sizeof(msg));

    // Mask with bits outside BIP320 (e.g. 0xffffffff) should be clamped to 0x1fffe000
    const char *json_set_mask = "{\"id\":null,\"method\":\"mining.set_version_mask\",\"params\":[\"ffffffff\"]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_set_mask));
    TEST_ASSERT_EQUAL(MINING_SET_VERSION_MASK, msg.method);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000, msg.version_mask);

    // Configure result with full mask should also clamp
    const char *json_cfg_mask = "{\"id\":1,\"result\":{\"version-rolling\":true,\"version-rolling.mask\":\"ffffffff\"},\"error\":null}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_cfg_mask));
    TEST_ASSERT_EQUAL(STRATUM_RESULT_CONFIGURE, msg.method);
    TEST_ASSERT_EQUAL_HEX32(0x1fffe000, msg.version_mask);
}

TEST_CASE("Parse stratum mining.notify version, nbits, ntime length validation", "[mining.notify]")
{
    memset(&msg, 0, sizeof(msg));

    // Short version (e.g. "2000000" - 7 chars instead of 8)
    const char *json_short_ver = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                 "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"2000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_short_ver));

    // Short nbits (e.g. "1705ae" - 6 chars instead of 8)
    const char *json_short_nbits = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                   "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_short_nbits));

    // Short ntime (e.g. "647025" - 6 chars instead of 8)
    const char *json_short_ntime = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                   "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_short_ntime));

    // Valid 8-char version, nbits, ntime
    const char *json_valid = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                             "[\"1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_valid));
    TEST_ASSERT_EQUAL(MINING_NOTIFY, msg.method);
    TEST_ASSERT_EQUAL_HEX32(0x20000000, s_test_job.version);
    TEST_ASSERT_EQUAL_HEX32(0x1705ae3a, s_test_job.nbits);
    TEST_ASSERT_EQUAL_HEX32(0x647025b5, s_test_job.ntime);
}

TEST_CASE("Parse stratum mining.notify job_id length validation", "[mining.notify]")
{
    memset(&msg, 0, sizeof(msg));

    // 32-char job_id exceeds sizeof(job->job_id) - 1 (31) and must be rejected
    const char *json_long_job_id = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                   "[\"12345678901234567890123456789012\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, json_long_job_id));

    // 31-char job_id fits perfectly
    const char *json_valid_job_id = "{\"id\":null,\"method\":\"mining.notify\",\"params\":"
                                    "[\"1234567890123456789012345678901\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"0200\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}";
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_valid_job_id));
    TEST_ASSERT_EQUAL_STRING("1234567890123456789012345678901", s_test_job.job_id);
}

TEST_CASE("Parse stratum mining.notify large coinbase suffix (multi-payout pool)", "[mining.notify]")
{
    memset(&msg, 0, sizeof(msg));

    // Construct a 2000-hex-char (1000 byte) coinbase_2 suffix representing multi-output pool
    static char c2_hex[2001];
    memset(c2_hex, 'a', 2000);
    c2_hex[2000] = '\0';

    static char json_buf[2500];
    snprintf(json_buf, sizeof(json_buf),
             "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job1\",\"0000000000000000000000000000000000000000000000000000000000000000\",\"0100\",\"%s\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}",
             c2_hex);

    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, json_buf));
    TEST_ASSERT_EQUAL(1000, s_test_job.coinbase_suffix_len);
    TEST_ASSERT_EQUAL_UINT8(0xaa, s_test_job.coinbase_suffix[0]);
    TEST_ASSERT_EQUAL_UINT8(0xaa, s_test_job.coinbase_suffix[999]);
}

typedef struct {
    const char *data;
    size_t length;
    size_t offset;
    size_t max_chunk;
    unsigned zero_reads;
    unsigned read_calls;
    unsigned stop_after;
    unsigned delay_ms;
    int largest_timeout_ms;
    bool timeout_on_eof;
} mock_transport_data_t;

static int mock_transport_read(esp_transport_handle_t transport, char *buffer,
                               int len, int timeout_ms)
{
    mock_transport_data_t *mock =
        (mock_transport_data_t *)esp_transport_get_context_data(transport);
    if (mock != NULL) {
        mock->read_calls++;
        mock->largest_timeout_ms = MAX(mock->largest_timeout_ms, timeout_ms);
        // Bound a broken receiver so regression failures cannot hang QEMU.
        if (mock->stop_after && mock->read_calls >= mock->stop_after) {
            return ERR_TCP_TRANSPORT_CONNECTION_FAILED;
        }
        if (mock->delay_ms) {
            vTaskDelay(MAX(1, pdMS_TO_TICKS(mock->delay_ms)));
        }
        if (mock->zero_reads) {
            mock->zero_reads--;
            return ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT;
        }
    }
    if (mock == NULL || mock->offset >= mock->length) {
        return (mock != NULL && mock->timeout_on_eof)
                   ? ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT
                   : ERR_TCP_TRANSPORT_CONNECTION_CLOSED_BY_FIN;
    }

    size_t remaining = mock->length - mock->offset;
    size_t bytes_to_copy = MIN((size_t)len, remaining);
    if (mock->max_chunk > 0 && bytes_to_copy > mock->max_chunk) {
        bytes_to_copy = mock->max_chunk;
    }

    memcpy(buffer, mock->data + mock->offset, bytes_to_copy);
    mock->offset += bytes_to_copy;
    return (int)bytes_to_copy;
}

static esp_transport_handle_t create_mock_transport(mock_transport_data_t *data)
{
    esp_transport_handle_t transport = esp_transport_init();
    if (transport == NULL ||
        esp_transport_set_context_data(transport, data) != ESP_OK ||
        esp_transport_set_func(transport, NULL, mock_transport_read, NULL,
                               NULL, NULL, NULL, NULL) != ESP_OK) {
        esp_transport_destroy(transport);
        return NULL;
    }
    return transport;
}

static char *test_receive_line_timeout(stratum_rx_stream_t *stream,
                                       esp_transport_handle_t transport,
                                       int timeout_ms)
{
    const char *line_buf = NULL;
    size_t line_len = 0;
    if (!stratum_rx_stream_read_line(stream, transport, timeout_ms, &line_buf, &line_len, NULL)) {
        return NULL;
    }
    char *copy = strndup(line_buf, line_len);
    stratum_rx_stream_consume_line(stream, line_len);
    return copy;
}

static char *test_receive_line(stratum_rx_stream_t *stream, esp_transport_handle_t transport)
{
    return test_receive_line_timeout(stream, transport, 5000);
}

TEST_CASE("Receive fragmented JSON-RPC line", "[stratum][security]")
{
    const char *json = "{\"id\":1,\"result\":true,\"error\":null}\n";
    mock_transport_data_t mock = {
        .data = json,
        .length = strlen(json),
        .max_chunk = 3,
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *line = test_receive_line(&stream, transport);
    TEST_ASSERT_NOT_NULL(line);
    TEST_ASSERT_EQUAL_STRING("{\"id\":1,\"result\":true,\"error\":null}", line);

    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
}

TEST_CASE("Receive preserves consecutive JSON-RPC lines", "[stratum][security]")
{
    const char *json =
        "{\"id\":1,\"result\":true}\n"
        "{\"id\":2,\"result\":false}\n";
    mock_transport_data_t mock = {
        .data = json,
        .length = strlen(json),
        .max_chunk = strlen(json),
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *first = test_receive_line(&stream, transport);
    char *second = test_receive_line(&stream, transport);
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_EQUAL_STRING("{\"id\":1,\"result\":true}", first);
    TEST_ASSERT_EQUAL_STRING("{\"id\":2,\"result\":false}", second);

    free(first);
    free(second);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
}

TEST_CASE("Receive rejects oversized JSON-RPC line", "[stratum][security]")
{
    size_t data_length = STRATUM_V1_MAX_JSON_LINE_SIZE + 2U;
    char *json = malloc(data_length);
    TEST_ASSERT_NOT_NULL(json);
    memset(json, 'a', data_length - 1U);
    json[data_length - 1U] = '\n';

    mock_transport_data_t mock = {
        .data = json,
        .length = data_length,
        .max_chunk = 1024,
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    TEST_ASSERT_NULL(test_receive_line(&stream, transport));

    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    mock.data = "{}\n";
    mock.length = 3;
    mock.offset = 0;
    char *line = test_receive_line(&stream, transport);
    TEST_ASSERT_EQUAL_STRING("{}", line);
    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
    free(json);
}

TEST_CASE("Receive accepts maximum line and preserves the next line", "[stratum][security]")
{
    const char *next_line = "{}\n";
    size_t data_length = STRATUM_V1_MAX_JSON_LINE_SIZE + 1U + strlen(next_line);
    char *data = malloc(data_length);
    TEST_ASSERT_NOT_NULL(data);
    memset(data, 'a', STRATUM_V1_MAX_JSON_LINE_SIZE);
    data[STRATUM_V1_MAX_JSON_LINE_SIZE] = '\n';
    memcpy(data + STRATUM_V1_MAX_JSON_LINE_SIZE + 1U, next_line, strlen(next_line));

    mock_transport_data_t mock = {
        .data = data,
        .length = data_length,
        .max_chunk = data_length,
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *maximum_line = test_receive_line(&stream, transport);
    char *second_line = test_receive_line(&stream, transport);
    TEST_ASSERT_NOT_NULL(maximum_line);
    TEST_ASSERT_EQUAL_size_t(STRATUM_V1_MAX_JSON_LINE_SIZE, strlen(maximum_line));
    TEST_ASSERT_EQUAL_STRING("{}", second_line);

    free(maximum_line);
    free(second_line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
    free(data);
}

TEST_CASE("Receive rejects embedded NUL", "[stratum][security]")
{
    const char data[] = {'{', '}', '\0', '\n'};
    mock_transport_data_t mock = {
        .data = data,
        .length = sizeof(data),
        .max_chunk = sizeof(data),
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    TEST_ASSERT_NULL(test_receive_line(&stream, transport));

    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
}

TEST_CASE("Receive bounds repeated empty timeout reads", "[stratum][timeout]")
{
    mock_transport_data_t mock = {.zero_reads = 100, .delay_ms = 10, .stop_after = 64};
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *line = test_receive_line_timeout(&stream, transport, 50);
    bool timed_out = line == NULL;
    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);

    TEST_ASSERT_TRUE(timed_out);
    TEST_ASSERT_GREATER_THAN(0, mock.read_calls);
    TEST_ASSERT_LESS_THAN(mock.stop_after, mock.read_calls);
    TEST_ASSERT_LESS_OR_EQUAL(50, mock.largest_timeout_ms);
}

TEST_CASE("Receive permits short timeout gaps before a complete line", "[stratum][timeout]")
{
    mock_transport_data_t mock = {
        .data = "{}\n", .length = 3, .zero_reads = 2, .delay_ms = 10, .stop_after = 64,
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *line = test_receive_line_timeout(&stream, transport, 500);
    bool received = line != NULL && strcmp(line, "{}") == 0;
    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);

    TEST_ASSERT_TRUE(received);
    TEST_ASSERT_EQUAL(3, mock.read_calls);
}

TEST_CASE("Receive timeout clears partial data before the next connection", "[stratum][timeout]")
{
    mock_transport_data_t mock = {
        .data = "{", .length = 1, .delay_ms = 10, .stop_after = 64, .timeout_on_eof = true,
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *line = test_receive_line_timeout(&stream, transport, 50);
    bool timed_out = line == NULL;
    unsigned reads_before_timeout = mock.read_calls;
    free(line);

    mock = (mock_transport_data_t){.data = "{}\n", .length = 3, .stop_after = 64};
    line = test_receive_line_timeout(&stream, transport, 500);
    bool clean_line = line != NULL && strcmp(line, "{}") == 0;
    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);

    TEST_ASSERT_TRUE(timed_out);
    TEST_ASSERT_LESS_THAN(64, reads_before_timeout);
    TEST_ASSERT_TRUE(clean_line);
}

TEST_CASE("Receive deadline also bounds slowly arriving incomplete frames", "[stratum][timeout]")
{
    char data[128];
    memset(data, ' ', sizeof(data));
    mock_transport_data_t mock = {
        .data = data, .length = sizeof(data), .max_chunk = 1,
        .delay_ms = 10, .stop_after = 64, .timeout_on_eof = true,
    };
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *line = test_receive_line_timeout(&stream, transport, 50);
    bool timed_out = line == NULL;
    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);

    TEST_ASSERT_TRUE(timed_out);
    TEST_ASSERT_GREATER_THAN(0, mock.offset);
    TEST_ASSERT_LESS_THAN(mock.stop_after, mock.read_calls);
}

TEST_CASE("Receive rejects nonpositive time budgets without reading", "[stratum][timeout]")
{
    mock_transport_data_t mock = {.data = "{}\n{}\n", .length = 6, .stop_after = 64};
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    char *zero = test_receive_line_timeout(&stream, transport, 0);
    char *negative = test_receive_line_timeout(&stream, transport, -1);
    StratumApiV1Message rx_msg = {0};
    stratum_v1_rx_status_t msg_status =
        STRATUM_V1_receive_message(transport, &stream, 0, &rx_msg, NULL, NULL);
    bool rejected = zero == NULL && negative == NULL &&
                    msg_status == STRATUM_V1_RX_TRANSPORT_ERROR;
    free(zero);
    free(negative);
    STRATUM_V1_reset_message(&rx_msg);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);

    TEST_ASSERT_TRUE(rejected);
    TEST_ASSERT_EQUAL(0, mock.read_calls);
}

TEST_CASE("STRATUM_V1_receive_message returns transport error on timeout", "[stratum][timeout]")
{
    mock_transport_data_t mock = {.zero_reads = 100, .delay_ms = 10, .stop_after = 64};
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    StratumApiV1Message rx_msg = {0};
    int64_t rx_time_us = 1234;
    stratum_v1_rx_status_t status =
        STRATUM_V1_receive_message(transport, &stream, 50, &rx_msg, NULL, &rx_time_us);
    STRATUM_V1_reset_message(&rx_msg);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);

    TEST_ASSERT_EQUAL(STRATUM_V1_RX_TRANSPORT_ERROR, status);
    TEST_ASSERT_GREATER_THAN(0, mock.read_calls);
    TEST_ASSERT_LESS_THAN(mock.stop_after, mock.read_calls);
    TEST_ASSERT_LESS_OR_EQUAL(50, mock.largest_timeout_ms);
}

TEST_CASE("Reject invalid numeric and trailing JSON-RPC values", "[stratum][security]")
{
    memset(&msg, 0, sizeof(msg));

    // Float id (including whole floats and exponential notation)
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "{\"id\":1.5,\"result\":true,\"error\":null}"));
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "{\"id\":1.0,\"result\":true,\"error\":null}"));
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "{\"id\":1e2,\"result\":true,\"error\":null}"));

    // Trailing garbage after valid JSON
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "{\"id\":1,\"result\":true,\"error\":null} trailing"));

    // Non-object JSON
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "true"));
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "[1, 2, 3]"));
    TEST_ASSERT_TRUE(STRATUM_V1_parse(&msg, "{\"id\":1,\"result\":true} \t\r\n"));
    TEST_ASSERT_FALSE(STRATUM_V1_parse(&msg, "{\"id\":1,\"result\":true}{}"));
}

#undef STRATUM_V1_parse

static char *make_payout_notify(size_t count)
{
    const char *prefix = "01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff0803a08601";
    const uint8_t user_script[] = {
        0x00, 0x14, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00, 0x11, 0x22,
        0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd
    };
    size_t capacity = count * 43U + 16U;
    uint8_t *suffix = malloc(capacity);
    TEST_ASSERT_NOT_NULL(suffix);
    memset(suffix, 0xff, 4);
    size_t pos = 4;
    if (count >= 253) {
        suffix[pos++] = 0xfd;
        suffix[pos++] = (uint8_t)count;
        suffix[pos++] = (uint8_t)(count >> 8);
    } else {
        suffix[pos++] = (uint8_t)count;
    }
    for (size_t i = 0; i < count; ++i) {
        uint64_t value = i == count - 1 ? 50000 : 1000;
        for (int b = 0; b < 8; ++b) suffix[pos++] = (uint8_t)(value >> (b * 8));
        if (i == count - 1) {
            suffix[pos++] = sizeof(user_script);
            memcpy(suffix + pos, user_script, sizeof(user_script));
            pos += sizeof(user_script);
        } else {
            suffix[pos++] = 34;
            suffix[pos++] = 0x51;
            suffix[pos++] = 0x20;
            memset(suffix + pos, 0, 32);
            for (int b = 0; b < 4; ++b) suffix[pos + b] = (uint8_t)(i >> (b * 8));
            pos += 32;
        }
    }
    memset(suffix + pos, 0, 4);
    pos += 4;

    size_t json_capacity = pos * 2 + 1024;
    char *json = malloc(json_capacity);
    TEST_ASSERT_NOT_NULL(json);
    size_t offset = snprintf(json, json_capacity,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"payouts\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\",\"%s\",\"", prefix);
    bin2hex(suffix, pos, json + offset, json_capacity - offset);
    offset += pos * 2;
    snprintf(json + offset, json_capacity - offset,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}\n{\"id\":7,\"result\":true}\n");
    free(suffix);
    return json;
}

TEST_CASE("Mine fragmented jobs with 110 1800 and 10000 coinbase payouts", "[stratum][mining.notify]")
{
    const size_t counts[] = {110, 1800, 10000, 110};
    // Reference hashes from Python hashlib over the serialized transaction and rolled extranonce2.
    const char *hashes[][2] = {
        {"3bea6b3cf57b9b40d7308b694d893a0b932dc023858b5ec3a1e348dcf9a2e9a6", "a3301a2e7a493901cce87f78d4ffe8b4593479d9c31a221e6db285cf50a25d14"},
        {"54257b73927b48262af74c4f57613c18d875cb3bc933360610a51555b1ecebb2", "69ba34f56c165e6d4e6f20006f3ece2403d17b1bf570253cfccc19126d066f17"},
        {"6b25d72ae69ede37bc6fb4741bcdb4f761ed36db635f528240472bc9d18daa97", "2724f38d0a807a82d4606ff4f84e907e6ced27db109abfbe3a2c35ff504bd0f3"},
        {"3bea6b3cf57b9b40d7308b694d893a0b932dc023858b5ec3a1e348dcf9a2e9a6", "a3301a2e7a493901cce87f78d4ffe8b4593479d9c31a221e6db285cf50a25d14"},
    };
    miner_job_t job = {0};
    StratumApiV1Message message = {0};
    StratumApiV1Message reply_msg = {0};
    for (size_t n = 0; n < sizeof(counts) / sizeof(counts[0]); ++n) {
        char *data = make_payout_notify(counts[n]);
        mock_transport_data_t mock = {.data = data, .length = strlen(data), .max_chunk = 733};
        esp_transport_handle_t transport = create_mock_transport(&mock);
        TEST_ASSERT_NOT_NULL(transport);
        stratum_rx_stream_t stream = {0};
        TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

        int64_t rx_time_us = 0;
        TEST_ASSERT_EQUAL(STRATUM_V1_RX_OK, STRATUM_V1_receive_message(transport, &stream, 10000, &message, &job, &rx_time_us));
        TEST_ASSERT_EQUAL(MINING_NOTIFY, message.method);
        TEST_ASSERT_EQUAL_size_t(counts[n] * 43U - (counts[n] >= 253 ? 1U : 3U), job.coinbase_suffix_len);

        TEST_ASSERT_EQUAL(STRATUM_V1_RX_OK, STRATUM_V1_receive_message(transport, &stream, 10000, &reply_msg, NULL, NULL));
        TEST_ASSERT_EQUAL(STRATUM_RESULT, reply_msg.method);
        TEST_ASSERT_EQUAL_INT(7, reply_msg.message_id);
        TEST_ASSERT_TRUE(reply_msg.response_success);
        STRATUM_V1_reset_message(&reply_msg);

        stratum_rx_stream_free(&stream);
        free(data);
        esp_transport_destroy(transport);
        job.extranonce2_len = 4;

        mining_notification_result_t result = {0};
        TEST_ASSERT_EQUAL(ESP_OK, coinbase_process_miner_job(&job,
            "bc1q42aueh0wluqpzg3ng32kvaugnx4thnxa7y625x.worker", true, &result));
        TEST_ASSERT_TRUE(result.total_value_satoshis == (counts[n] - 1) * 1000U + 50000U);
        TEST_ASSERT_TRUE(result.user_value_satoshis == 50000);
        TEST_ASSERT_EQUAL_INT(MAX_COINBASE_TX_OUTPUTS, result.output_count);
        TEST_ASSERT_EQUAL_INT(counts[n] - MAX_COINBASE_TX_OUTPUTS, result.others_count);

        for (size_t roll = 0; roll < 2; ++roll) {
            uint8_t expected[32];
            hex2bin(hashes[n][roll], expected, sizeof(expected));
            asic_job_t work;
            TEST_ASSERT_TRUE(mining_build_asic_job(&job, 0x05040302U + roll, 0, &work));
            TEST_ASSERT_EQUAL_MEMORY(expected, work.merkle_root, sizeof(expected));
        }
    }

    free(job.coinbase_prefix);
    free(job.coinbase_suffix);
    STRATUM_V1_reset_message(&message);
}

TEST_CASE("Receive reconnect clears a truncated large line", "[stratum][security]")
{
    char data[4096];
    memset(data, 'a', sizeof(data));
    mock_transport_data_t mock = {.data = data, .length = sizeof(data), .max_chunk = 731};
    esp_transport_handle_t transport = create_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    TEST_ASSERT_NULL(test_receive_line(&stream, transport));
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));
    mock.data = "{}\n";
    mock.length = 3;
    mock.offset = 0;
    char *line = test_receive_line(&stream, transport);
    TEST_ASSERT_EQUAL_STRING("{}", line);
    free(line);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
}
