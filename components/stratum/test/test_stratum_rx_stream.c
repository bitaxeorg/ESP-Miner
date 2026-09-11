#include "unity.h"
#include "stratum_rx_stream.h"
#include "stratum_api.h"
#include "utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>

#define STREAM_TEST_TIMEOUT_MS 5000

typedef struct {
    const char *data;
    size_t length;
    size_t offset;
    size_t max_chunk;
    unsigned read_calls;
    unsigned stop_after;
    unsigned delay_ms;
    bool timeout_on_eof;
} stream_mock_transport_t;

static int stream_mock_read(esp_transport_handle_t transport, char *buffer,
                            int len, int timeout_ms)
{
    (void)timeout_ms;
    stream_mock_transport_t *mock =
        (stream_mock_transport_t *)esp_transport_get_context_data(transport);
    if (mock != NULL) {
        mock->read_calls++;
        if (mock->stop_after && mock->read_calls >= mock->stop_after) {
            return ERR_TCP_TRANSPORT_CONNECTION_FAILED;
        }
        if (mock->delay_ms) {
            vTaskDelay(MAX(1, pdMS_TO_TICKS(mock->delay_ms)));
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

static esp_transport_handle_t create_stream_mock_transport(stream_mock_transport_t *data)
{
    esp_transport_handle_t transport = esp_transport_init();
    if (transport == NULL ||
        esp_transport_set_context_data(transport, data) != ESP_OK ||
        esp_transport_set_func(transport, NULL, stream_mock_read, NULL,
                               NULL, NULL, NULL, NULL) != ESP_OK) {
        esp_transport_destroy(transport);
        return NULL;
    }
    return transport;
}

TEST_CASE("stratum_rx_stream splices large coinb2 across odd chunk boundaries", "[stratum][rx_stream]")
{
    const size_t suffix_len = 2500U;
    uint8_t *expected_suffix = malloc(suffix_len);
    TEST_ASSERT_NOT_NULL(expected_suffix);
    for (size_t i = 0; i < suffix_len; ++i) {
        expected_suffix[i] = (uint8_t)((i * 73U + 19U) & 0xFFU);
    }

    size_t json_cap = suffix_len * 2U + 512U;
    char *json = malloc(json_cap);
    TEST_ASSERT_NOT_NULL(json);
    size_t offset = (size_t)snprintf(
        json, json_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job42\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    bin2hex(expected_suffix, suffix_len, json + offset, json_cap - offset);
    offset += suffix_len * 2U;
    offset += (size_t)snprintf(
        json + offset, json_cap - offset,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}\n");

    stream_mock_transport_t mock = {
        .data = json,
        .length = offset,
        .max_chunk = 37, // Odd chunk size exercises hex carry across chunks
    };
    esp_transport_handle_t transport = create_stream_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    size_t raw_len = 0;
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, &raw_len));
    TEST_ASSERT_NOT_NULL(line_buf);
    TEST_ASSERT_EQUAL_size_t(offset - 1U, raw_len);
    TEST_ASSERT_NOT_NULL(strstr(line_buf, "\"01000000\",\"*\",[]"));

    size_t c2_len = 0;
    TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "0102", &c2_len));
    TEST_ASSERT_TRUE(stratum_rx_stream_has_coinb2(&stream, "*", &c2_len));
    TEST_ASSERT_EQUAL_size_t(suffix_len, c2_len);

    size_t taken_len = 0;
    uint8_t *taken = stratum_rx_stream_take_coinb2(&stream, &taken_len);
    TEST_ASSERT_NOT_NULL(taken);
    TEST_ASSERT_EQUAL_size_t(suffix_len, taken_len);
    TEST_ASSERT_EQUAL_MEMORY(expected_suffix, taken, suffix_len);
    TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "*", NULL));
    TEST_ASSERT_NULL(stratum_rx_stream_take_coinb2(&stream, NULL));

    stratum_rx_stream_consume_line(&stream, line_len);
    stratum_rx_stream_free(&stream);
    free(taken);
    free(json);
    free(expected_suffix);
    esp_transport_destroy(transport);
}

TEST_CASE("stratum_rx_stream supports params before method and discards unconsumed coinb2", "[stratum][rx_stream]")
{
    const size_t suffix_len = 2200U;
    size_t json_cap = suffix_len * 2U + 512U;
    char *json = malloc(json_cap);
    TEST_ASSERT_NOT_NULL(json);

    size_t offset = (size_t)snprintf(
        json, json_cap,
        "{\"params\":[\"job99\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    memset(json + offset, 'a', suffix_len * 2U);
    offset += suffix_len * 2U;
    offset += (size_t)snprintf(
        json + offset, json_cap - offset,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true],"
        "\"method\":\"mining.notify\",\"id\":null}\n{\"id\":2,\"result\":true}\n");

    stream_mock_transport_t mock = {
        .data = json,
        .length = offset,
        .max_chunk = 509,
    };
    esp_transport_handle_t transport = create_stream_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    size_t c2_len = 0;
    TEST_ASSERT_TRUE(stratum_rx_stream_has_coinb2(&stream, "*", &c2_len));
    TEST_ASSERT_EQUAL_size_t(suffix_len, c2_len);

    // Consuming without taking coinb2 must automatically discard the buffer
    stratum_rx_stream_consume_line(&stream, line_len);
    TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "*", NULL));
    TEST_ASSERT_NULL(stratum_rx_stream_take_coinb2(&stream, NULL));

    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    TEST_ASSERT_EQUAL_STRING("{\"id\":2,\"result\":true}", line_buf);
    stratum_rx_stream_consume_line(&stream, line_len);
    stratum_rx_stream_free(&stream);

    free(json);
    esp_transport_destroy(transport);
}

TEST_CASE("stratum_rx_stream invalidates streamed coinb2 on odd length or invalid hex", "[stratum][rx_stream]")
{
    const size_t hex_len = 4400U;
    size_t json_cap = hex_len + 512U;
    char *json = malloc(json_cap);
    TEST_ASSERT_NOT_NULL(json);

    // 1. Odd number of hex characters (4401 chars)
    size_t offset = (size_t)snprintf(
        json, json_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job_odd\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    memset(json + offset, 'b', hex_len + 1U);
    offset += hex_len + 1U;
    offset += (size_t)snprintf(
        json + offset, json_cap - offset,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}\n");

    stream_mock_transport_t mock = {
        .data = json,
        .length = offset,
        .max_chunk = 251,
    };
    esp_transport_handle_t transport = create_stream_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "*", NULL));
    TEST_ASSERT_NULL(stratum_rx_stream_take_coinb2(&stream, NULL));
    stratum_rx_stream_consume_line(&stream, line_len);
    esp_transport_destroy(transport);

    // 2. Invalid hex character ('z') in even-length streamed coinb2
    offset = (size_t)snprintf(
        json, json_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job_badhex\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    memset(json + offset, 'c', hex_len);
    json[offset + hex_len - 10U] = 'z';
    offset += hex_len;
    offset += (size_t)snprintf(
        json + offset, json_cap - offset,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}\n");

    mock.data = json;
    mock.length = offset;
    mock.offset = 0;
    transport = create_stream_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "*", NULL));
    TEST_ASSERT_NULL(stratum_rx_stream_take_coinb2(&stream, NULL));
    stratum_rx_stream_consume_line(&stream, line_len);
    stratum_rx_stream_free(&stream);

    free(json);
    esp_transport_destroy(transport);
}

TEST_CASE("stratum_rx_stream rejects oversized non-notify method", "[stratum][rx_stream]")
{
    const size_t payload_len = STRATUM_V1_MAX_JSON_LINE_SIZE + 512U;
    size_t json_cap = payload_len + 256U;
    char *json = malloc(json_cap);
    TEST_ASSERT_NOT_NULL(json);

    size_t offset = (size_t)snprintf(
        json, json_cap,
        "{\"id\":null,\"method\":\"client.show_message\",\"params\":[\"a\",\"b\",\"c\",\"");
    memset(json + offset, 'd', payload_len);
    offset += payload_len;
    offset += (size_t)snprintf(json + offset, json_cap - offset, "\"]}\n");

    stream_mock_transport_t mock = {
        .data = json,
        .length = offset,
        .max_chunk = 512,
    };
    esp_transport_handle_t transport = create_stream_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    TEST_ASSERT_FALSE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    stratum_rx_stream_free(&stream);

    free(json);
    esp_transport_destroy(transport);
}

typedef struct {
    const char *prefix;
    size_t prefix_len;
    size_t hex_len;
    const char *suffix;
    size_t suffix_len;
    size_t offset;
} generated_notify_transport_t;

static int generated_notify_read(esp_transport_handle_t transport, char *buffer,
                                 int len, int timeout_ms)
{
    (void)timeout_ms;
    generated_notify_transport_t *gen =
        (generated_notify_transport_t *)esp_transport_get_context_data(transport);
    size_t total = gen->prefix_len + gen->hex_len + gen->suffix_len;
    if (gen == NULL || gen->offset >= total) {
        return ERR_TCP_TRANSPORT_CONNECTION_CLOSED_BY_FIN;
    }

    size_t max_copy = MIN((size_t)len, 733U);
    size_t copied = 0;
    while (copied < max_copy && gen->offset < total) {
        if (gen->offset < gen->prefix_len) {
            size_t avail = MIN(max_copy - copied, gen->prefix_len - gen->offset);
            memcpy(buffer + copied, gen->prefix + gen->offset, avail);
            copied += avail;
            gen->offset += avail;
        } else if (gen->offset < gen->prefix_len + gen->hex_len) {
            size_t avail = MIN(max_copy - copied, (gen->prefix_len + gen->hex_len) - gen->offset);
            memset(buffer + copied, 'a', avail);
            copied += avail;
            gen->offset += avail;
        } else {
            size_t suf_off = gen->offset - (gen->prefix_len + gen->hex_len);
            size_t avail = MIN(max_copy - copied, gen->suffix_len - suf_off);
            memcpy(buffer + copied, gen->suffix + suf_off, avail);
            copied += avail;
            gen->offset += avail;
        }
    }
    return (int)copied;
}

TEST_CASE("stratum_rx_stream rejects coinb2 exceeding MAX_COINBASE_SUFFIX_LEN", "[stratum][rx_stream]")
{
    const char *prefix =
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"oversized\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"";
    const char *suffix = "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}\n";

    generated_notify_transport_t gen = {
        .prefix = prefix,
        .prefix_len = strlen(prefix),
        .hex_len = ((size_t)MAX_COINBASE_SUFFIX_LEN + 1U) * 2U,
        .suffix = suffix,
        .suffix_len = strlen(suffix),
        .offset = 0,
    };

    esp_transport_handle_t transport = esp_transport_init();
    TEST_ASSERT_NOT_NULL(transport);
    TEST_ASSERT_EQUAL(ESP_OK, esp_transport_set_context_data(transport, &gen));
    TEST_ASSERT_EQUAL(ESP_OK, esp_transport_set_func(transport, NULL, generated_notify_read,
                                                     NULL, NULL, NULL, NULL, NULL));
    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    TEST_ASSERT_FALSE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "*", NULL));
    TEST_ASSERT_NULL(stratum_rx_stream_take_coinb2(&stream, NULL));
    stratum_rx_stream_free(&stream);

    esp_transport_destroy(transport);
}

TEST_CASE("stratum_rx_stream isolates two concurrent streams reading in turns", "[stratum][rx_stream]")
{
    const size_t suffix_len = 2400U;
    uint8_t *expected_a = malloc(suffix_len);
    uint8_t *expected_b = malloc(suffix_len);
    TEST_ASSERT_NOT_NULL(expected_a);
    TEST_ASSERT_NOT_NULL(expected_b);
    for (size_t i = 0; i < suffix_len; ++i) {
        expected_a[i] = (uint8_t)((i * 31U + 7U) & 0xFFU);
        expected_b[i] = (uint8_t)((i * 53U + 113U) & 0xFFU);
    }

    size_t json_cap = suffix_len * 2U + 512U;
    char *json_a = malloc(json_cap);
    char *json_b = malloc(json_cap);
    TEST_ASSERT_NOT_NULL(json_a);
    TEST_ASSERT_NOT_NULL(json_b);

    size_t off_a = (size_t)snprintf(
        json_a, json_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"poolA\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    bin2hex(expected_a, suffix_len, json_a + off_a, json_cap - off_a);
    off_a += suffix_len * 2U;
    off_a += (size_t)snprintf(
        json_a + off_a, json_cap - off_a,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",true]}\n{\"id\":11,\"result\":true}\n");

    size_t off_b = (size_t)snprintf(
        json_b, json_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"poolB\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"02000000\",\"");
    bin2hex(expected_b, suffix_len, json_b + off_b, json_cap - off_b);
    off_b += suffix_len * 2U;
    off_b += (size_t)snprintf(
        json_b + off_b, json_cap - off_b,
        "\",[],\"20000000\",\"1705ae3a\",\"647025b5\",false]}\n{\"id\":22,\"result\":false}\n");

    stream_mock_transport_t mock_a = { .data = json_a, .length = off_a, .max_chunk = 113 };
    stream_mock_transport_t mock_b = { .data = json_b, .length = off_b, .max_chunk = 97 };
    esp_transport_handle_t transport_a = create_stream_mock_transport(&mock_a);
    esp_transport_handle_t transport_b = create_stream_mock_transport(&mock_b);
    TEST_ASSERT_NOT_NULL(transport_a);
    TEST_ASSERT_NOT_NULL(transport_b);

    stratum_rx_stream_t stream_a = {0};
    stratum_rx_stream_t stream_b = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream_a));
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream_b));

    const char *line_a = NULL;
    const char *line_b = NULL;
    size_t len_a = 0;
    size_t len_b = 0;

    // Read line 1 from both streams before consuming either
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream_a, transport_a, STREAM_TEST_TIMEOUT_MS, &line_a, &len_a, NULL));
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream_b, transport_b, STREAM_TEST_TIMEOUT_MS, &line_b, &len_b, NULL));
    TEST_ASSERT_NOT_NULL(strstr(line_a, "\"poolA\""));
    TEST_ASSERT_NOT_NULL(strstr(line_b, "\"poolB\""));

    size_t c2_len_a = 0;
    size_t c2_len_b = 0;
    TEST_ASSERT_TRUE(stratum_rx_stream_has_coinb2(&stream_a, "*", &c2_len_a));
    TEST_ASSERT_TRUE(stratum_rx_stream_has_coinb2(&stream_b, "*", &c2_len_b));
    TEST_ASSERT_EQUAL_size_t(suffix_len, c2_len_a);
    TEST_ASSERT_EQUAL_size_t(suffix_len, c2_len_b);

    uint8_t *taken_b = stratum_rx_stream_take_coinb2(&stream_b, &c2_len_b);
    uint8_t *taken_a = stratum_rx_stream_take_coinb2(&stream_a, &c2_len_a);
    TEST_ASSERT_NOT_NULL(taken_a);
    TEST_ASSERT_NOT_NULL(taken_b);
    TEST_ASSERT_EQUAL_MEMORY(expected_a, taken_a, suffix_len);
    TEST_ASSERT_EQUAL_MEMORY(expected_b, taken_b, suffix_len);

    stratum_rx_stream_consume_line(&stream_a, len_a);
    stratum_rx_stream_consume_line(&stream_b, len_b);

    // Read second lines in interleaved order
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream_b, transport_b, STREAM_TEST_TIMEOUT_MS, &line_b, &len_b, NULL));
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream_a, transport_a, STREAM_TEST_TIMEOUT_MS, &line_a, &len_a, NULL));
    TEST_ASSERT_EQUAL_STRING("{\"id\":22,\"result\":false}", line_b);
    TEST_ASSERT_EQUAL_STRING("{\"id\":11,\"result\":true}", line_a);
    stratum_rx_stream_consume_line(&stream_a, len_a);
    stratum_rx_stream_consume_line(&stream_b, len_b);

    stratum_rx_stream_free(&stream_a);
    stratum_rx_stream_free(&stream_b);
    free(taken_a);
    free(taken_b);
    free(json_a);
    free(json_b);
    free(expected_a);
    free(expected_b);
    esp_transport_destroy(transport_a);
    esp_transport_destroy(transport_b);
}

TEST_CASE("stratum_rx_stream_free discards unread bytes across reconnect", "[stratum][rx_stream]")
{
    const char *pool_a_data = "{\"id\":1,\"result\":true}\n{\"id\":2,\"result\":true}\n";
    const char *pool_b_data = "{\"id\":99,\"result\":false}\n";
    stream_mock_transport_t mock_a = {
        .data = pool_a_data,
        .length = strlen(pool_a_data),
        .max_chunk = strlen(pool_a_data),
    };
    stream_mock_transport_t mock_b = {
        .data = pool_b_data,
        .length = strlen(pool_b_data),
        .max_chunk = strlen(pool_b_data),
    };
    esp_transport_handle_t transport_a = create_stream_mock_transport(&mock_a);
    esp_transport_handle_t transport_b = create_stream_mock_transport(&mock_b);
    TEST_ASSERT_NOT_NULL(transport_a);
    TEST_ASSERT_NOT_NULL(transport_b);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport_a, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    TEST_ASSERT_EQUAL_STRING("{\"id\":1,\"result\":true}", line_buf);
    stratum_rx_stream_consume_line(&stream, line_len);

    // Simulate closing connection A while line 2 is still buffered, then reconnecting to pool B
    stratum_rx_stream_free(&stream);
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport_b, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
    TEST_ASSERT_EQUAL_STRING("{\"id\":99,\"result\":false}", line_buf);
    stratum_rx_stream_consume_line(&stream, line_len);
    stratum_rx_stream_free(&stream);

    esp_transport_destroy(transport_a);
    esp_transport_destroy(transport_b);
}

TEST_CASE("stratum_rx_stream handles unclosed large coinb2 quote without losing next line", "[stratum][rx_stream]")
{
    const size_t hex_len = 5000U;
    size_t payload_cap = hex_len + 512U;
    char *payload = malloc(payload_cap);
    TEST_ASSERT_NOT_NULL(payload);

    size_t off = (size_t)snprintf(
        payload, payload_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job_bad\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    memset(payload + off, 'a', hex_len);
    off += hex_len;
    // Deliberately omit closing quote on coinb2 before newline, followed by a valid response line
    off += (size_t)snprintf(payload + off, payload_cap - off, "\n{\"id\":77,\"result\":true}\n");

    const size_t chunk_sizes[] = { off, 1024U };
    for (size_t i = 0; i < sizeof(chunk_sizes) / sizeof(chunk_sizes[0]); ++i) {
        stream_mock_transport_t mock = {
            .data = payload,
            .length = off,
            .max_chunk = chunk_sizes[i],
        };
        esp_transport_handle_t transport = create_stream_mock_transport(&mock);
        TEST_ASSERT_NOT_NULL(transport);

        stratum_rx_stream_t stream = {0};
        TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

        const char *line_buf = NULL;
        size_t line_len = 0;
        TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
        TEST_ASSERT_NOT_NULL(line_buf);
        TEST_ASSERT_FALSE(stratum_rx_stream_has_coinb2(&stream, "*", NULL));
        stratum_rx_stream_consume_line(&stream, line_len);

        // Next pipelined JSON-RPC line must still be readable and intact
        TEST_ASSERT_TRUE(stratum_rx_stream_read_line(&stream, transport, STREAM_TEST_TIMEOUT_MS, &line_buf, &line_len, NULL));
        TEST_ASSERT_EQUAL_STRING("{\"id\":77,\"result\":true}", line_buf);
        stratum_rx_stream_consume_line(&stream, line_len);

        stratum_rx_stream_free(&stream);
        esp_transport_destroy(transport);
    }

    free(payload);
}

TEST_CASE("stratum_rx_stream timeout discards partial streamed coinb2", "[stratum][rx_stream][timeout]")
{
    const size_t hex_len = 5000U;
    size_t payload_cap = hex_len + 256U;
    char *payload = malloc(payload_cap);
    TEST_ASSERT_NOT_NULL(payload);

    size_t off = (size_t)snprintf(
        payload, payload_cap,
        "{\"id\":null,\"method\":\"mining.notify\",\"params\":[\"job_stall\","
        "\"0000000000000000000000000000000000000000000000000000000000000000\","
        "\"01000000\",\"");
    memset(payload + off, 'a', hex_len);
    off += hex_len;

    stream_mock_transport_t mock = {
        .data = payload,
        .length = off,
        .delay_ms = 10,
        .stop_after = 64,
        .timeout_on_eof = true,
    };
    esp_transport_handle_t transport = create_stream_mock_transport(&mock);
    TEST_ASSERT_NOT_NULL(transport);

    stratum_rx_stream_t stream = {0};
    TEST_ASSERT_TRUE(stratum_rx_stream_init(&stream));

    const char *line_buf = NULL;
    size_t line_len = 0;
    bool timed_out = !stratum_rx_stream_read_line(&stream, transport, 50, &line_buf, &line_len, NULL);
    unsigned reads_before_timeout = mock.read_calls;
    size_t offset_before_timeout = mock.offset;
    bool has_coinb2 = stratum_rx_stream_has_coinb2(&stream, "*", NULL);
    uint8_t *taken = stratum_rx_stream_take_coinb2(&stream, NULL);

    mock = (stream_mock_transport_t){.data = "{}\n", .length = 3, .stop_after = 64};
    bool clean_read = stratum_rx_stream_read_line(&stream, transport, 500, &line_buf, &line_len, NULL);
    bool clean_line = clean_read && line_buf != NULL && strcmp(line_buf, "{}") == 0;
    if (clean_read) {
        stratum_rx_stream_consume_line(&stream, line_len);
    }

    free(taken);
    stratum_rx_stream_free(&stream);
    esp_transport_destroy(transport);
    free(payload);

    TEST_ASSERT_TRUE(timed_out);
    TEST_ASSERT_EQUAL_size_t(off, offset_before_timeout);
    TEST_ASSERT_LESS_THAN(64, reads_before_timeout);
    TEST_ASSERT_FALSE(has_coinb2);
    TEST_ASSERT_NULL(taken);
    TEST_ASSERT_TRUE(clean_line);
}
