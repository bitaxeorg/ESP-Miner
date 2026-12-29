#include "unity.h"

#include "asic_common.h"
#include "bm13xx_test_harness.h"
#include "global_state.h"
#include "stratum_api.h"
#include "sv2_protocol.h"
#include "utils.h"

#include <string.h>

typedef struct {
    char bytes[256];
    size_t length;
} sv1_capture_t;

static int capture_sv1_write(esp_transport_handle_t transport,
                             const char *buffer, int length, int timeout_ms)
{
    (void)timeout_ms;
    sv1_capture_t *capture =
        (sv1_capture_t *)esp_transport_get_context_data(transport);
    TEST_ASSERT_NOT_NULL(capture);
    TEST_ASSERT_GREATER_THAN_INT(0, length);
    TEST_ASSERT_LESS_THAN_UINT32(sizeof(capture->bytes), (uint32_t)length);
    memcpy(capture->bytes, buffer, (size_t)length);
    capture->bytes[length] = '\0';
    capture->length = (size_t)length;
    return length;
}

static esp_transport_handle_t create_sv1_capture(sv1_capture_t *capture)
{
    esp_transport_handle_t transport = esp_transport_init();
    if (transport == NULL ||
        esp_transport_set_context_data(transport, capture) != ESP_OK ||
        esp_transport_set_func(transport, NULL, NULL, capture_sv1_write,
                               NULL, NULL, NULL, NULL) != ESP_OK) {
        esp_transport_destroy(transport);
        return NULL;
    }
    return transport;
}

/* Fixed wire values, including CRC5. Expected bytes are not built by the
 * production encoder or by a second copy of the version-mask algorithm. */
static const uint8_t full_mask_command[] = {
    0x55, 0xaa, 0x51, 0x09, 0x00, 0xa4, 0x90, 0x00, 0xff, 0xff, 0x1c,
};

static void assert_packet(const uint8_t expected[11], size_t index)
{
    const bm13xx_harness_packet_t *packet = bm13xx_harness_packet(index);
    TEST_ASSERT_EQUAL_UINT(11, packet->length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, packet->bytes, 11);
}

static void queue_job_response(const bm13xx_harness_driver_t *driver,
                               uint8_t version_high, uint8_t version_low)
{
    /* The receive fake supplies an already-framed response. CRC validation is
     * outside this harness; the last byte marks a job rather than a register. */
    const uint8_t response[] = {
        0xaa, 0x55, 0x9b, 0x04, 0x4c, 0x0a, 0x00,
        driver->response_job_id, version_high, version_low, 0x80,
    };
    bm13xx_harness_queue_response(response);
}

TEST_CASE("BM13xx version mask register command remains byte exact",
          "[asic][version-rolling][characterization]")
{
    static const struct {
        uint32_t mask;
        uint8_t expected[11];
    } cases[] = {
        {0,          {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 0, 0, 0x17}},
        {0x00002000, {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 0, 1, 0x12}},
        {0x00200000, {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 1, 0, 0x0b}},
        {0x02468000, {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 0x12, 0x34, 6}},
        {0x1fffe000, {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 0xff, 0xff, 0x1c}},
        /* Bits outside the hardware's 16-bit rolling field are discarded. */
        {0xe0001fff, {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 0, 0, 0x17}},
        {0xffffffff, {0x55, 0xaa, 0x51, 9, 0, 0xa4, 0x90, 0, 0xff, 0xff, 0x1c}},
    };

    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        bm13xx_harness_begin(&bm13xx_harness_drivers[d]);
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            bm13xx_harness_clear_packets();
            bm13xx_harness_drivers[d].set_version_mask(cases[c].mask);
            TEST_ASSERT_EQUAL_UINT(1, bm13xx_harness_packet_count());
            assert_packet(cases[c].expected, 0);
        }
        bm13xx_harness_end();
    }
}

TEST_CASE("BM13xx initialization enables the full version rolling mask",
          "[asic][version-rolling][characterization]")
{
    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[d];
        GlobalState *state = bm13xx_harness_begin(driver);
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(2, driver->init(state), driver->name);
        unsigned mask_count = 0;
        for (size_t p = 0; p < bm13xx_harness_packet_count(); p++) {
            const bm13xx_harness_packet_t *packet = bm13xx_harness_packet(p);
            if (packet->length == 11 && packet->bytes[5] == 0xa4) {
                assert_packet(full_mask_command, p);
                mask_count++;
            }
        }
        TEST_ASSERT_EQUAL_UINT_MESSAGE(driver->init_mask_count, mask_count, driver->name);
        bm13xx_harness_end();
    }
}

TEST_CASE("BM13xx response version bits reconstruct rolled block versions",
          "[asic][version-rolling][characterization]")
{
    static const struct {
        uint32_t base_version;
        uint8_t wire_bytes[2];
        uint32_t expected_version;
    } cases[] = {
        {0x20000004, {0x00, 0x00}, 0x20000004},
        {0x20000004, {0x00, 0x01}, 0x20002004},
        {0x20000004, {0x00, 0x03}, 0x20006004},
        {0x20000004, {0x01, 0x00}, 0x20200004},
        {0x20000004, {0x80, 0x00}, 0x30000004},
        {0x20000004, {0xff, 0xff}, 0x3fffe004},
        /* Rolled version bits clear previously set bits within the version mask. */
        {0x21002004, {0x00, 0x00}, 0x20000004},
        {0x21002004, {0x00, 0x01}, 0x20002004},
        {0x21002004, {0x00, 0x02}, 0x20004004},
        {0x20002004, {0x00, 0x02}, 0x20004004},
        /* Base version with BIP-8/9 voting bit 16 set (0x20010004) cleared when rolled bit 16 is 0. */
        {0x20010004, {0x00, 0x00}, 0x20000004},
        {0x20010004, {0x00, 0x01}, 0x20002004},
    };

    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[d];
        GlobalState *state = bm13xx_harness_begin(driver);
        TEST_ASSERT_EQUAL_UINT8(2, driver->init(state));
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            bm13xx_harness_set_job(cases[c].base_version, true, true);
            queue_job_response(driver, cases[c].wire_bytes[0], cases[c].wire_bytes[1]);
            const task_result *result = driver->process_work(state);
            TEST_ASSERT_NOT_NULL(result);
            TEST_ASSERT_EQUAL_HEX32(cases[c].expected_version, result->rolled_version);
            TEST_ASSERT_EQUAL_HEX32(cases[c].base_version, result->job.version);
            TEST_ASSERT_EQUAL_HEX32(0x0a4c049b, result->nonce);
            uint8_t expected_asic_nr = (strcmp(driver->name, "BM1373") == 0) ? 0 : 1;
            TEST_ASSERT_EQUAL_UINT8(expected_asic_nr, result->asic_nr);
            uint16_t expected_core_id = (strcmp(driver->name, "BM1373") == 0) ? 310 : 77;
            TEST_ASSERT_EQUAL_UINT16(expected_core_id, result->core_id);
            TEST_ASSERT_EQUAL_UINT8(3, result->small_core_id);
            /* ESP-IDF's Unity build does not enable the UINT64 assertions. */
            TEST_ASSERT_TRUE(result->timestamp_us == UINT64_C(123456789));
            TEST_ASSERT_EQUAL_INT(REGISTER_INVALID, result->register_type);
            TEST_ASSERT_NULL(driver->process_work(state)); /* response consumed */
        }
        bm13xx_harness_end();
    }
}

TEST_CASE("BM13xx missing jobs and register replies do not produce rolled shares",
          "[asic][version-rolling][characterization]")
{
    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[d];
        GlobalState *state = bm13xx_harness_begin(driver);
        TEST_ASSERT_EQUAL_UINT8(2, driver->init(state));
        TEST_ASSERT_NULL(driver->process_work(state));
        for (unsigned flags = 0; flags < 3; flags++) {
            bm13xx_harness_set_job(0x20000004, (flags & 1) != 0, (flags & 2) != 0);
            queue_job_response(driver, 0xff, 0xff);
            TEST_ASSERT_NULL(driver->process_work(state));
        }
        bm13xx_harness_set_job(0x20000004, true, true);
        queue_job_response(driver, 0, 1);
        TEST_ASSERT_NOT_NULL(driver->process_work(state));

        /* A register result must clear the previous job snapshot and nonce. */
        const uint8_t register_response[] = {
            0xaa, 0x55, 0x12, 0x34, 0x56, 0x78, 0, 0x4c, 0, 0, 0,
        };
        bm13xx_harness_queue_response(register_response);
        const task_result *result = driver->process_work(state);
        TEST_ASSERT_NOT_NULL(result);
        TEST_ASSERT_EQUAL_INT(REGISTER_ERROR_COUNT, result->register_type);
        TEST_ASSERT_EQUAL_HEX32(0x12345678, result->value);
        TEST_ASSERT_EQUAL_HEX32(0, result->rolled_version);
        TEST_ASSERT_EQUAL_HEX32(0, result->nonce);
        const uint8_t empty_job[sizeof(asic_job_t)] = {0};
        TEST_ASSERT_EQUAL_HEX8_ARRAY(empty_job, &result->job, sizeof(empty_job));
        const uint8_t unknown_register[] = {
            0xaa, 0x55, 0, 0, 0, 0, 0, 1, 0, 0, 0,
        };
        bm13xx_harness_queue_response(unknown_register);
        TEST_ASSERT_NULL(driver->process_work(state));
        bm13xx_harness_end();
    }
}

TEST_CASE("BM1373 version mask writes retry without changing command bytes",
          "[asic][version-rolling][characterization]")
{
    const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[3];
    bm13xx_harness_begin(driver);
    for (unsigned failures = 0; failures <= 3; failures++) {
        bm13xx_harness_clear_packets();
        bm13xx_harness_fail_writes(failures);
        driver->set_version_mask(BIP320_VERSION_ROLLING_MASK);
        unsigned attempts = failures < 3 ? failures + 1 : 3;
        TEST_ASSERT_EQUAL_UINT(attempts, bm13xx_harness_packet_count());
        TEST_ASSERT_EQUAL_UINT(attempts - 1, bm13xx_harness_delay_count());
        for (unsigned p = 0; p < attempts; p++) {
            assert_packet(full_mask_command, p);
        }
    }
    bm13xx_harness_end();
}

TEST_CASE("BM13xx rolled version reaches SV1 and SV2 share messages byte exact",
          "[asic][version-rolling][stratum][characterization]")
{
    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[d];
        GlobalState *state = bm13xx_harness_begin(driver);
        TEST_ASSERT_EQUAL_UINT8(2, driver->init(state));
        const uint32_t base_version = 0x20000004;
        bm13xx_harness_set_job(base_version, true, true);
        queue_job_response(driver, 0, 1);
        const task_result *result = driver->process_work(state);
        TEST_ASSERT_NOT_NULL(result);
        const uint32_t rolled_version = result->rolled_version;
        const uint32_t version_bits = rolled_version & result->job.version_mask;
        TEST_ASSERT_EQUAL_HEX32(0x20002004, rolled_version);
        TEST_ASSERT_EQUAL_HEX32(0x00002000, version_bits);

        /* Capture the bytes at the transport seam without a network peer. */
        sv1_capture_t sv1_capture = {0};
        esp_transport_handle_t sv1_transport = create_sv1_capture(&sv1_capture);
        TEST_ASSERT_NOT_NULL(sv1_transport);
        int sv1_length = STRATUM_V1_submit_share(
            sv1_transport, 7, "worker", "job-1", "0000000000000000",
            0x64658bd8, result->nonce, version_bits, NULL);
        const char *expected_sv1 =
            "{\"id\":7,\"method\":\"mining.submit\",\"params\":["
            "\"worker\",\"job-1\",\"0000000000000000\","
            "\"64658bd8\",\"0a4c049b\",\"00002000\"]}\n";
        TEST_ASSERT_EQUAL_INT((int)strlen(expected_sv1), sv1_length);
        TEST_ASSERT_EQUAL_UINT((size_t)sv1_length, sv1_capture.length);
        TEST_ASSERT_EQUAL_STRING(expected_sv1, sv1_capture.bytes);
        esp_transport_destroy(sv1_transport);

        uint8_t sv2_message[SV2_SUBMIT_SHARES_MAX_FRAME_SIZE] = {0};
        int sv2_length = sv2_build_submit_shares(
            sv2_message, sizeof(sv2_message), 0x11223344, 0x55667788,
            0x90abcdef, result->nonce, 0x64658bd8, rolled_version, NULL, 0);
        const uint8_t expected_sv2[] = {
            0x00, 0x80, SV2_MSG_SUBMIT_SHARES_STANDARD, 0x18, 0x00, 0x00,
            0x44, 0x33, 0x22, 0x11,
            0x88, 0x77, 0x66, 0x55,
            0xef, 0xcd, 0xab, 0x90,
            0x9b, 0x04, 0x4c, 0x0a,
            0xd8, 0x8b, 0x65, 0x64,
            0x04, 0x20, 0x00, 0x20,
        };
        TEST_ASSERT_EQUAL_INT(sizeof(expected_sv2), sv2_length);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_sv2, sv2_message, sizeof(expected_sv2));
        bm13xx_harness_end();
    }
}

TEST_CASE("BM13xx rolled version clears pre-set mask voting bits and formats BIP-310 share correctly",
          "[asic][version-rolling][stratum][bip310]")
{
    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[d];
        GlobalState *state = bm13xx_harness_begin(driver);
        TEST_ASSERT_EQUAL_UINT8(2, driver->init(state));

        /* Base version with BIP-8/9 voting bit 16 (0x00010000) and soft-fork bit 2 (0x04) set: 0x20010004. */
        const uint32_t base_version = 0x20010004;
        bm13xx_harness_set_job(base_version, true, true);

        /* ASIC finds share where version counter is 0x0001 (bit 13 set, bit 16 cleared to 0). */
        queue_job_response(driver, 0, 1);
        const task_result *result = driver->process_work(state);
        TEST_ASSERT_NOT_NULL(result);

        /* Driver must clear pre-set voting bit 16 and set rolled bit 13 -> 0x20002004. */
        const uint32_t rolled_version = result->rolled_version;
        TEST_ASSERT_EQUAL_HEX32(0x20002004, rolled_version);

        /* BIP-310 version_bits must mask against version_mask (0x00002000), not XOR diff. */
        const uint32_t version_bits = rolled_version & result->job.version_mask;
        TEST_ASSERT_EQUAL_HEX32(0x00002000, version_bits);

        /* BIP-310 pool reconstruction: (job & ~mask) | (bits & mask) must equal rolled_version. */
        const uint32_t pool_version = (base_version & ~result->job.version_mask) | (version_bits & result->job.version_mask);
        TEST_ASSERT_EQUAL_HEX32(rolled_version, pool_version);

        /* Verify wire JSON formatting with "00002000" parameter. */
        sv1_capture_t sv1_capture = {0};
        esp_transport_handle_t sv1_transport = create_sv1_capture(&sv1_capture);
        TEST_ASSERT_NOT_NULL(sv1_transport);
        int sv1_length = STRATUM_V1_submit_share(
            sv1_transport, 10, "worker", "job-2", "0000000000000000",
            0x64658bd8, result->nonce, version_bits, NULL);
        const char *expected_sv1 =
            "{\"id\":10,\"method\":\"mining.submit\",\"params\":["
            "\"worker\",\"job-2\",\"0000000000000000\","
            "\"64658bd8\",\"0a4c049b\",\"00002000\"]}\n";
        TEST_ASSERT_EQUAL_INT((int)strlen(expected_sv1), sv1_length);
        TEST_ASSERT_EQUAL_UINT((size_t)sv1_length, sv1_capture.length);
        TEST_ASSERT_EQUAL_STRING(expected_sv1, sv1_capture.bytes);
        esp_transport_destroy(sv1_transport);

        bm13xx_harness_end();
    }
}

TEST_CASE("BM1373 computes HCN and partitions chip addresses across nonce space",
          "[asic][bm1373]")
{
    const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[3];
    GlobalState *state = bm13xx_harness_begin(driver);
    state->DEVICE_CONFIG.family.asic_count = 2;
    state->DEVICE_CONFIG.family.voltage_domains = 2;
    state->DEVICE_CONFIG.family.asic.core_count = 432;
    state->POWER_MANAGEMENT_MODULE.frequency_value = 327.0f;
    state->POWER_MANAGEMENT_MODULE.actual_frequency = 327.0f;

    TEST_ASSERT_EQUAL_UINT8(2, driver->init(state));

    bool saw_addr_00 = false;
    bool saw_addr_10 = false;
    bool saw_io_drive_00 = false;
    bool saw_io_drive_10 = false;
    for (size_t i = 0; i < bm13xx_harness_packet_count(); i++) {
        const bm13xx_harness_packet_t *pkt = bm13xx_harness_packet(i);
        // SET_ADDRESS command: 55 AA 40 05 <addr> 00 <crc5>
        if (pkt->length == 7 && pkt->bytes[2] == 0x40 && pkt->bytes[5] == 0x00) {
            if (pkt->bytes[4] == 0x00) saw_addr_00 = true;
            if (pkt->bytes[4] == 0x10) saw_addr_10 = true;
        }
        // Per-chip domain-end IO drive write (0x58): 55 AA 41 09 <addr> 58 ...
        if (pkt->length == 11 && pkt->bytes[2] == 0x41 && pkt->bytes[5] == 0x58) {
            if (pkt->bytes[4] == 0x00) saw_io_drive_00 = true;
            if (pkt->bytes[4] == 0x10) saw_io_drive_10 = true;
        }
    }
    TEST_ASSERT_TRUE(saw_addr_00);
    TEST_ASSERT_TRUE(saw_addr_10);
    TEST_ASSERT_TRUE(saw_io_drive_00);
    TEST_ASSERT_TRUE(saw_io_drive_10);

    // Exact 327.0 MHz with real asic_count = 2:
    // floor((2^32 / 512) * (16 / 128) * 25 / 327 * 0.5) - 268 = 40083 - 268 = 39815 (0x00009B87)
    uint32_t expected_hcn = calculate_bm_hcn(128, 0x10, 1.0, 327.0f, 2, 432);
    TEST_ASSERT_EQUAL_HEX32(0x00009B87, expected_hcn);

    // Chip address A[6:0] sits in nonce[22:16]; nonce[24] (Core[7]) must not affect asic_nr.
    bm13xx_harness_set_job(0x20000000, true, true);
    const uint8_t chip0_resp[] = {0xaa, 0x55, 0x9b, 0x04, 0x4c, 0x0a, 0x00, driver->response_job_id, 0x00, 0x00, 0x80};
    bm13xx_harness_queue_response(chip0_resp);
    const task_result *r0 = driver->process_work(state);
    TEST_ASSERT_NOT_NULL(r0);
    TEST_ASSERT_EQUAL_UINT8(0, r0->asic_nr);

    bm13xx_harness_set_job(0x20000000, true, true);
    const uint8_t chip1_resp[] = {0xaa, 0x55, 0x9a, 0x14, 0x4c, 0x0a, 0x00, driver->response_job_id, 0x00, 0x00, 0x80};
    bm13xx_harness_queue_response(chip1_resp);
    const task_result *r1 = driver->process_work(state);
    TEST_ASSERT_NOT_NULL(r1);
    TEST_ASSERT_EQUAL_UINT8(1, r1->asic_nr);

    bm13xx_harness_end();

    // All four BM13xx drivers emit the exact same 11-byte broadcast HCN wire command.
    extern void bm1366_test_set_hash_counting_number(uint32_t hcn);
    extern void bm1368_test_set_hash_counting_number(uint32_t hcn);
    extern void bm1370_test_set_hash_counting_number(uint32_t hcn);
    extern bool bm1373_test_set_hash_counting_number(uint32_t hcn);

    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        bm13xx_harness_begin(&bm13xx_harness_drivers[d]);
        bm13xx_harness_clear_packets();
        switch (d) {
            case 0: bm1366_test_set_hash_counting_number(expected_hcn); break;
            case 1: bm1368_test_set_hash_counting_number(expected_hcn); break;
            case 2: bm1370_test_set_hash_counting_number(expected_hcn); break;
            case 3: TEST_ASSERT_TRUE(bm1373_test_set_hash_counting_number(expected_hcn)); break;
        }
        TEST_ASSERT_EQUAL_UINT(1, bm13xx_harness_packet_count());
        const bm13xx_harness_packet_t *hcn_pkt = bm13xx_harness_packet(0);
        TEST_ASSERT_EQUAL_UINT(11, hcn_pkt->length);
        TEST_ASSERT_EQUAL_HEX8(0x51, hcn_pkt->bytes[2]);
        TEST_ASSERT_EQUAL_HEX8(0x10, hcn_pkt->bytes[5]);
        uint32_t wire_hcn = ((uint32_t)hcn_pkt->bytes[6] << 24) |
                            ((uint32_t)hcn_pkt->bytes[7] << 16) |
                            ((uint32_t)hcn_pkt->bytes[8] << 8) |
                            (uint32_t)hcn_pkt->bytes[9];
        TEST_ASSERT_EQUAL_HEX32(0x00009B87, wire_hcn);
        bm13xx_harness_end();
    }
}

TEST_CASE("BM1373 decodes monotonic 9-bit core_id from nonce[31:23]",
          "[asic][bm1373]")
{
    const bm13xx_harness_driver_t *bm1373 = NULL;
    for (size_t d = 0; d < BM13XX_HARNESS_DRIVER_COUNT; d++) {
        if (strcmp(bm13xx_harness_drivers[d].name, "BM1373") == 0) {
            bm1373 = &bm13xx_harness_drivers[d];
            break;
        }
    }
    TEST_ASSERT_NOT_NULL(bm1373);

    GlobalState *state = bm13xx_harness_begin(bm1373);
    TEST_ASSERT_EQUAL_UINT8(2, bm1373->init(state));

    static const struct {
        uint32_t host_nonce;
        uint16_t expected_core_id;
    } cases[] = {
        {0x00000000U, 0},
        {0x00800000U, 1},                   // Core[0] at nonce[23]
        {0x01000000U, 2},                   // Core[1] at nonce[24]
        {0xD7800000U, 431},                 // Last active core (0x1AF << 23)
        {0x9B801234U, 311},                 // (0x9B801234 >> 23) & 0x1FF
        {0xFF800000U, 511},                 // All 9 core bits set
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bm13xx_harness_set_job(0x20000000, true, true);
        uint32_t n = cases[i].host_nonce;
        const uint8_t response[] = {
            0xaa, 0x55,
            (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n,
            0x00, bm1373->response_job_id, 0x00, 0x00, 0x80,
        };
        bm13xx_harness_queue_response(response);
        const task_result *result = bm1373->process_work(state);
        TEST_ASSERT_NOT_NULL(result);
        TEST_ASSERT_EQUAL_UINT16(cases[i].expected_core_id, result->core_id);
    }

    bm13xx_harness_end();
}

TEST_CASE("Effective hardware version mask and degradation cover sparse and narrow BIP310 masks",
          "[asic][version-rolling][bip310]")
{
    static const struct {
        uint32_t pool_mask;
        uint32_t expected_hw_mask;
        bool expected_degraded;
    } bm1370_cases[] = {
        {0x1fffe000, 0x1fffe000, false},
        {0x000fe000, 0x000fe000, false},
        {0x0001e000, 0x0001e000, false},
        {0x0003c000, 0x0003c000, false},
        {0x0011e000, 0x0001e000, false}, // 4 contiguous bits in HW, isolated bit 20 left for SW
        {0x1f00e000, 0x1f000000, false}, // 5 contiguous high bits in HW, low 3 bits left for SW
        {0x000aa000, 0x000aa000, true},  // no contiguous 4-bit run; passed through and flagged degraded
        {0x0000e000, 0x0000e000, true},  // 3 contiguous bits < 4
        {0x00006000, 0x00006000, true},  // 2 low bits < 4
        {0x18000000, 0x18000000, true},  // 2 high bits < 4
        {0x00000000, 0x00000000, true},  // no rolling bits
    };

    for (size_t i = 0; i < sizeof(bm1370_cases) / sizeof(bm1370_cases[0]); i++) {
        uint32_t hw = 0;
        bool degraded = asic_resolve_version_mask(bm1370_cases[i].pool_mask, BIP320_VERSION_ROLLING_MASK, 2040, 128, 1, &hw);
        TEST_ASSERT_EQUAL_HEX32(bm1370_cases[i].expected_hw_mask, hw);
        TEST_ASSERT_EQUAL(bm1370_cases[i].expected_degraded, degraded);
    }

    // BM1366 (894/112 -> 3 small-core bits) needs only 3 contiguous bits
    TEST_ASSERT_FALSE(asic_resolve_version_mask(0x0000e000, BIP320_VERSION_ROLLING_MASK, 894, 112, 1, NULL));
    TEST_ASSERT_TRUE(asic_resolve_version_mask(0x000aa000, BIP320_VERSION_ROLLING_MASK, 894, 112, 1, NULL));

    // BM1397 rolls 4 midstates in software; sparse masks are fine as long as >= 2 bits are allowed
    TEST_ASSERT_FALSE(asic_resolve_version_mask(0x000aa000, 0, 672, 168, 4, NULL));
    TEST_ASSERT_FALSE(asic_resolve_version_mask(0x18000000, 0, 672, 168, 4, NULL));
    TEST_ASSERT_TRUE(asic_resolve_version_mask(0x00002000, 0, 672, 168, 4, NULL));
    TEST_ASSERT_TRUE(asic_resolve_version_mask(0x00000000, 0, 672, 168, 4, NULL));
}

TEST_CASE("BM13xx result decoder preserves SW-rolled bits when pool mask is sparse",
          "[asic][version-rolling][bip310]")
{
    const bm13xx_harness_driver_t *driver = &bm13xx_harness_drivers[2]; // BM1370
    GlobalState *state = bm13xx_harness_begin(driver);
    TEST_ASSERT_EQUAL_UINT8(2, driver->init(state));

    asic_job_t job = {
        .version = 0x20100000,       // bit 20 rolled in software
        .version_mask = 0x0011e000,  // effective HW mask is 0x0001e000, SW mask is 0x00100000
        .hw_version_mask = 0x0001e000,
    };
    bm13xx_harness_install_job(2, &job);

    // Hardware rolls bits 13..16 to 0x0005 (0x0000a000); bit 20 is 0 in wire_version.
    queue_job_response(driver, 0x00, 0x05);
    const task_result *result = driver->process_work(state);
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_HEX32(0x2010a000, result->rolled_version);
    TEST_ASSERT_EQUAL_HEX32(0x0010a000, result->rolled_version & result->job.version_mask);

    bm13xx_harness_end();
}
