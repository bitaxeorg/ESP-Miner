#include "asic_internal.h"
#include "crc.h"

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

static const uint8_t *g_rx_data = NULL;
static size_t g_rx_len = 0;
static size_t g_rx_off = 0;
static size_t g_chunk_limit = 1;
static int64_t g_fake_time_us = 0;

static int16_t fuzz_uart_rx(uint8_t *buffer, uint16_t size, uint16_t timeout_ms)
{
    (void)timeout_ms;
    if (!buffer || size == 0) {
        return -1;
    }
    g_fake_time_us += 100;
    if (g_rx_off >= g_rx_len) {
        return 0;
    }
    size_t avail = g_rx_len - g_rx_off;
    size_t n = size;
    if (n > g_chunk_limit) {
        n = g_chunk_limit;
    }
    if (n > avail) {
        n = avail;
    }
    memcpy(buffer, g_rx_data + g_rx_off, n);
    g_rx_off += n;
    return (int16_t)n;
}

static int64_t fuzz_get_time(void)
{
    g_fake_time_us += 50;
    return g_fake_time_us;
}

// Unused link stubs for non-fuzzed helpers in asic_common.c
int16_t SERIAL_rx(uint8_t *buf, uint16_t size, uint16_t timeout_ms) { return fuzz_uart_rx(buf, size, timeout_ms); }
bool asic_job_store_init(void *s, uint16_t n) { (void)s; (void)n; return true; }
void asic_job_store_destroy(void *s) { (void)s; }
void asic_job_store_invalidate_all(void *s) { (void)s; }
const void *asic_job_store_lookup(const void *s, uint8_t id) { (void)s; (void)id; return NULL; }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 3) {
        return 0;
    }

    // Fuzz CRC helpers directly (copy into mutable buffer for non-const crc5/crc16 signatures)
    uint8_t crc_buf[256];
    size_t crc_len = size > sizeof(crc_buf) ? sizeof(crc_buf) : size;
    memcpy(crc_buf, data, crc_len);
    (void)crc5(crc_buf, (uint8_t)((crc_len > 31 ? 31 : crc_len) * 8));
    (void)crc16(crc_buf, (uint16_t)crc_len);

    // Fuzz receive_work_with_io with varying frame sizes (9 or 11 bytes) and chunking
    int frame_size = (data[0] & 1) ? 11 : 9;
    g_chunk_limit = 1 + (data[1] % 16);
    g_rx_data = data + 2;
    g_rx_len = size - 2;
    g_rx_off = 0;
    g_fake_time_us = 1000;

    uint8_t out_buf[16];
    for (int i = 0; i < 8 && g_rx_off < g_rx_len; i++) {
        uint64_t ts = 0;
        (void)receive_work_with_io(out_buf, frame_size, &ts, fuzz_uart_rx, fuzz_get_time);
    }

    return 0;
}

#ifndef USE_LIBFUZZER
int main(void)
{
    uint8_t seed[16] = { 0, 3, 0xaa, 0x55, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07 };
    LLVMFuzzerTestOneInput(seed, sizeof(seed));
    printf("fuzz_asic_serial_frame: smoke test completed cleanly (ASan+UBSan)\n");
    return 0;
}
#endif
