#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>
#include <math.h>
#include <arpa/inet.h>
#include "asic_common.h"
#include "asic_internal.h"
#include "bm_job_packet.h"
#include "bm1397.h"
#include "mining.h"
#include "serial.h"
#include "esp_log.h"
#include "crc.h"
#include "esp_timer.h"
#include "pll.h"
#include "utils.h"

#define PREAMBLE 0xAA55

static const char * TAG = "common";
static char asic_chain_error[96];

static void format_asic_indices(char *buffer, size_t buffer_size, int first_index, int end_index)
{
    size_t offset = 0;

    for (int index = first_index; index < end_index; index++) {
        int written = snprintf(buffer + offset, buffer_size - offset, "%s%d", index == first_index ? "" : ",", index);
        if (written < 0 || (size_t) written >= buffer_size - offset) {
            snprintf(buffer, buffer_size, "%d-%d", first_index, end_index - 1);
            return;
        }

        offset += written;
    }
}

void clear_asic_chain_error(void)
{
    asic_chain_error[0] = '\0';
}

const char *get_asic_chain_error(void)
{
    return asic_chain_error[0] == '\0' ? NULL : asic_chain_error;
}

unsigned char _reverse_bits(unsigned char num)
{
    unsigned char reversed = 0;
    int i;

    for (i = 0; i < 8; i++) {
        reversed <<= 1;      // Left shift the reversed variable by 1
        reversed |= num & 1; // Use bitwise OR to set the rightmost bit of reversed to the current bit of num
        num >>= 1;           // Right shift num by 1 to get the next bit
    }

    return reversed;
}

int _largest_power_of_two(int num)
{
    int power = 0;

    while (num > 1) {
        num = num >> 1;
        power++;
    }

    return 1 << power;
}

int _next_power_of_two(int num)
{
    if (num <= 1)
        return 1;

    int power = 1;

    while (power < num) {
        power <<= 1;
    }

    return power;
}

int count_asic_chips_with_id_alias(uint16_t asic_count, uint16_t chip_id, uint16_t chip_id_alias, int chip_id_response_length)
{
    uint8_t buffer[11] = {0};

    clear_asic_chain_error();

    int chip_counter = 0;
    while (true) {
        int received = SERIAL_rx(buffer, chip_id_response_length, 1000);
        if (received == 0) break;

        if (received == -1) {
            ESP_LOGE(TAG, "Error reading CHIP_ID");
            break;
        }

        if (received != chip_id_response_length) {
            ESP_LOGE(TAG, "Invalid CHIP_ID response length: expected %d, got %d", chip_id_response_length, received);
            ESP_LOG_BUFFER_HEX(TAG, buffer, received);
            break;
        }

        uint16_t received_preamble = (buffer[0] << 8) | buffer[1];
        if (received_preamble != PREAMBLE) {
            ESP_LOGW(TAG, "Preamble mismatch: expected 0x%04x, got 0x%04x", PREAMBLE, received_preamble);
            ESP_LOG_BUFFER_HEX(TAG, buffer, received);
            continue;
        }

        uint16_t received_chip_id = (buffer[2] << 8) | buffer[3];
        if (received_chip_id != chip_id && received_chip_id != chip_id_alias) {
            if (chip_id == chip_id_alias) {
                ESP_LOGW(TAG, "CHIP_ID response mismatch: expected 0x%04x, got 0x%04x", chip_id, received_chip_id);
            } else {
                ESP_LOGW(TAG, "CHIP_ID response mismatch: expected 0x%04x or 0x%04x, got 0x%04x", chip_id, chip_id_alias, received_chip_id);
            }
            ESP_LOG_BUFFER_HEX(TAG, buffer, received);
            continue;
        }

        if (crc5(buffer + 2, received - 2) != 0) {
            ESP_LOGW(TAG, "Checksum failed on CHIP_ID response");
            ESP_LOG_BUFFER_HEX(TAG, buffer, received);
            continue;
        }

        ESP_LOGI(TAG, "Chip %d detected: CORE_NUM: 0x%02x ADDR: 0x%02x", chip_counter, buffer[4], buffer[5]);

        chip_counter++;
    }    
    
    if (chip_counter != asic_count) {
        ESP_LOGE(TAG, "%i chip(s) detected on the chain, expected %i", chip_counter, asic_count);

        char asic_indices[64];
        if (chip_counter < asic_count) {
            format_asic_indices(asic_indices, sizeof(asic_indices), chip_counter, asic_count);
            snprintf(asic_chain_error, sizeof(asic_chain_error), "ASIC %s not found", asic_indices);
        } else {
            format_asic_indices(asic_indices, sizeof(asic_indices), asic_count, chip_counter);
            snprintf(asic_chain_error, sizeof(asic_chain_error), "Unexpected ASIC %s detected", asic_indices);
        }
        ESP_LOGE(TAG, "%s", asic_chain_error);

        return 0;
    }

    return chip_counter;
}

int count_asic_chips(uint16_t asic_count, uint16_t chip_id, int chip_id_response_length)
{
    return count_asic_chips_with_id_alias(asic_count, chip_id, chip_id, chip_id_response_length);
}

esp_err_t receive_work(uint8_t * buffer, int buffer_size, uint64_t *out_timestamp_us)
{
    return receive_work_with_io(buffer, buffer_size, out_timestamp_us, SERIAL_rx, esp_timer_get_time);
}

esp_err_t receive_work_with_io(uint8_t *buffer, int buffer_size, uint64_t *out_timestamp_us,
                               int16_t (*rx_fn)(uint8_t *, uint16_t, uint16_t),
                               int64_t (*time_fn)(void))
{
    if (buffer == NULL) {
        ESP_LOGE(TAG, "Missing ASIC response buffer");
        return ESP_FAIL;
    }

    // CRC5 takes an 8-bit length that excludes the two preamble bytes.
    if (buffer_size < 3 || buffer_size > UINT8_MAX + 2) {
        ESP_LOGE(TAG, "Invalid response buffer size %i", buffer_size);
        return ESP_FAIL;
    }

    const uint16_t timeout_ms = 10000;
    const int64_t deadline_ms = time_fn() / 1000 + timeout_ms;
    int64_t remaining_ms = timeout_ms;
    int buffered = 0;
    bool seeking_preamble = false;
    int received;

    do {
        uint16_t requested = seeking_preamble ? 1 : buffer_size - buffered;
        received = rx_fn(buffer + buffered, requested, (uint16_t) remaining_ms);
        if (received <= 0) {
            break;
        }

        buffered += received;
        if (seeking_preamble) {
            if (buffered == 2 && buffer[1] == (PREAMBLE & 0xFF)) {
                seeking_preamble = false;
            } else {
                buffer[0] = buffer[buffered - 1];
                buffered = buffer[0] == (PREAMBLE >> 8) ? 1 : 0;
            }
        } else if (buffered == buffer_size) {
            uint16_t received_preamble = (buffer[0] << 8) | buffer[1];
            if (received_preamble != PREAMBLE) {
                ESP_LOGW(TAG, "ASIC response preamble mismatch: got 0x%04x, expected 0x%04x",
                         received_preamble, PREAMBLE);
            } else if (crc5(buffer + 2, buffer_size - 2) != 0) {
                ESP_LOGW(TAG, "CRC5 failed on ASIC response");
            } else {
                if (out_timestamp_us) {
                    *out_timestamp_us = time_fn();
                }
                return ESP_OK;
            }

            // Preserve a following frame already started inside the invalid candidate.
            int preamble_offset = -1;
            for (int index = 1; index < buffer_size - 1; ++index) {
                if (buffer[index] == (PREAMBLE >> 8) &&
                    buffer[index + 1] == (PREAMBLE & 0xFF)) {
                    preamble_offset = index;
                    break;
                }
            }
            if (preamble_offset >= 0) {
                buffered = buffer_size - preamble_offset;
                memmove(buffer, buffer + preamble_offset, buffered);
            } else {
                buffer[0] = buffer[buffer_size - 1];
                buffered = buffer[0] == (PREAMBLE >> 8) ? 1 : 0;
                seeking_preamble = true;
            }
        }

        remaining_ms = deadline_ms - time_fn() / 1000;
    } while (remaining_ms > 0);

    if (out_timestamp_us) {
        *out_timestamp_us = time_fn();
    }
    if (received < 0) {
        ESP_LOGE(TAG, "UART error in serial RX");
    } else {
        ESP_LOGD(TAG, "UART timeout waiting for ASIC response");
    }
    return ESP_FAIL;
}

void get_difficulty_mask(uint8_t difficulty_power, uint8_t *job_difficulty_mask)
{
    // Register 0x14 (TICKET_MASK) filters candidate nonces by requiring `difficulty_power` leading zero bits.
    // The mask is a contiguous bitmask (1 << power) - 1, representing difficulty 2^power.
    uint32_t mask = (difficulty_power >= 32) ? 0xFFFFFFFFU : ((1U << difficulty_power) - 1);

    job_difficulty_mask[0] = 0x00;
    job_difficulty_mask[1] = 0x14; // TICKET_MASK

    job_difficulty_mask[2] = _reverse_bits((mask >> 24) & 0xFF);
    job_difficulty_mask[3] = _reverse_bits((mask >> 16) & 0xFF);
    job_difficulty_mask[4] = _reverse_bits((mask >>  8) & 0xFF);
    job_difficulty_mask[5] = _reverse_bits( mask        & 0xFF);
}

uint8_t calculate_effective_asic_difficulty(double expected_ghs)
{
    double raw_diff = expected_ghs * 1e9 / NONCE_SPACE;
    if (raw_diff < 1.5) {
        return 0;
    }

    return (uint8_t)(log2(raw_diff / 1.5) + 1);
}

static uint32_t longest_contiguous_run(uint32_t mask, int *out_len)
{
    uint32_t best = 0, run = 0;
    int best_len = 0, len = 0;

    for (int i = 0; i < 32; i++) {
        uint32_t bit = UINT32_C(1) << i;
        if (mask & bit) {
            run |= bit;
            if (++len > best_len) {
                best_len = len;
                best = run;
            }
        } else {
            run = 0;
            len = 0;
        }
    }
    if (out_len) {
        *out_len = best_len;
    }
    return best;
}

static uint8_t small_core_bits(size_t small_cores, size_t cores)
{
    if (cores == 0 || small_cores < cores) {
        return 0;
    }
    unsigned midstates = (unsigned)(_next_power_of_two((int)small_cores) / _next_power_of_two((int)cores));
    return (uint8_t)__builtin_ctz(midstates);
}

static uint32_t effective_hw_version_mask(uint32_t version_mask, uint32_t hw_version_mask, uint8_t sc_bits, int *out_best_len)
{
    uint32_t hw = version_mask & hw_version_mask;
    int best_len = 0;
    uint32_t best_run = longest_contiguous_run(hw, &best_len);
    if (out_best_len) {
        *out_best_len = best_len;
    }
    return (best_len >= sc_bits) ? best_run : hw;
}

bool asic_resolve_version_mask(uint32_t version_mask, uint32_t hw_version_mask, size_t small_cores, size_t cores, uint8_t packet_midstates, uint32_t *out_effective_hw_mask)
{
    uint8_t sc_bits = small_core_bits(small_cores, cores);
    int best_len = 0;
    uint32_t eff = effective_hw_version_mask(version_mask, hw_version_mask, sc_bits, &best_len);
    if (out_effective_hw_mask) {
        *out_effective_hw_mask = eff;
    }
    if (hw_version_mask != 0) {
        return best_len < sc_bits;
    }
    uint8_t midstates = (packet_midstates > 0) ? packet_midstates : 1;
    int pop = __builtin_popcount(version_mask);
    return (pop < 32) && ((UINT64_C(1) << pop) < (uint64_t)midstates);
}

uint16_t bm_address_stride(uint16_t addr_space, uint16_t max_addr_stride, size_t asic_count)
{
    if (addr_space == 0 || max_addr_stride == 0 || asic_count == 0 || asic_count > addr_space) {
        return 0;
    }

    uint16_t stride = (uint16_t)(addr_space / asic_count);
    return (stride > max_addr_stride) ? max_addr_stride : stride;
}

double bm_serial_nonces_per_core(uint16_t addr_space, uint16_t max_addr_stride, size_t asic_count, size_t cores)
{
    uint16_t stride = bm_address_stride(addr_space, max_addr_stride, asic_count);
    if (stride == 0 || cores == 0) {
        return 0.0;
    }

    int cores_up = _next_power_of_two((int)cores);
    return (NONCE_SPACE / (double)cores_up) * ((double)stride / (double)addr_space);
}

uint32_t calculate_bm_hcn(uint16_t addr_space, uint16_t max_addr_stride, double nonce_percent, float frequency_mhz, size_t asic_count, size_t cores)
{
    if (nonce_percent <= 0.0 || frequency_mhz <= 0.0f) {
        return 0;
    }

    double hcn_space = bm_serial_nonces_per_core(addr_space, max_addr_stride, asic_count, cores);
    if (hcn_space <= 0.0) {
        return 0;
    }

    double hcn_raw = nonce_percent * (hcn_space * (double)FREQ_MULT / (double)frequency_mhz * 0.5);
    if (hcn_raw <= (double)BM13XX_HCN_RELOAD_OVERRUN) {
        return 0;
    }

    return (uint32_t)hcn_raw - BM13XX_HCN_RELOAD_OVERRUN;
}

float calculate_bm_hcn_timeout_ms(uint32_t hcn, size_t small_cores, size_t cores, uint64_t version_size, float timeout_percent)
{
    if (hcn == 0 || cores == 0 || small_cores < cores) {
        return 0.0f;
    }

    int cores_up = _next_power_of_two((int)cores);
    int small_cores_up = _next_power_of_two((int)small_cores);
    float midstates = (float)small_cores_up / (float)cores_up;
    float serial_versions = (float)version_size / midstates;
    if (serial_versions < 1.0f) {
        serial_versions = 1.0f;
    }

    // 1 HCN unit = 2 periods of the 25 MHz crystal = 80 ns = 1 / 12,500 ms
    float fullspace_timeout_ms = serial_versions * ((float)hcn / 12500.0f);
    return timeout_percent * fullspace_timeout_ms;
}

float calculate_bm_timeout_ms(uint16_t addr_space, uint16_t max_addr_stride, float frequency_mhz, size_t asic_count, size_t small_cores, size_t cores, uint64_t version_size, float timeout_percent)
{
    if (small_cores < cores || frequency_mhz <= 0.0f) {
        return 0.0f;
    }

    double serial_nonces = bm_serial_nonces_per_core(addr_space, max_addr_stride, asic_count, cores);
    if (serial_nonces <= 0.0) {
        return 0.0f;
    }

    // Round up to the nearest power of 2 some asic constants
    int cores_up = _next_power_of_two((int)cores);
    int small_cores_up = _next_power_of_two((int)small_cores);

    // Calculate the time to scan the full nonce * version space
    // effectively how many iterations we have to do
    // First we remove the parallel nonces/versions
    // then we end up with `time = space / frequency`
    float midstates = (float)small_cores_up / (float)cores_up;
    float serial_versions = (float)version_size / midstates;
    if (serial_versions < 1.0f) {
        serial_versions = 1.0f;
    }
    float fullspace_timeout_ms = serial_versions * (float)serial_nonces / (frequency_mhz * 1000.0f);

    return timeout_percent * fullspace_timeout_ms;
}

bool bm13xx_decode_job_result(asic_job_store_t *store,
                              uint8_t small_core_bits,
                              uint16_t address_stride,
                              uint32_t wire_nonce,
                              uint8_t wire_chip_slot,
                              uint16_t wire_version,
                              task_result *result)
{
    if (address_stride == 0 || result == NULL) {
        return false;
    }

    uint8_t slot = bm_decode_wire_job_slot(wire_chip_slot, small_core_bits);
    uint8_t small_core_id = bm_decode_wire_sub_id(wire_chip_slot, small_core_bits);

    if (!asic_job_store_lookup(store, slot, &result->job)) {
        return false;
    }

    uint32_t nonce_h = ntohl(wire_nonce);
    uint8_t asic_nr = (uint8_t)(((nonce_h >> 17) & 0xff) / address_stride);
    uint8_t core_id = (uint8_t)((nonce_h >> 25) & 0x7f);
    uint32_t version_bits = ((uint32_t)ntohs(wire_version) << 13);
    uint32_t mask = effective_hw_version_mask(result->job.version_mask, BIP320_VERSION_ROLLING_MASK, small_core_bits, NULL);
    result->rolled_version = (result->job.version & ~mask) | (version_bits & mask);
    result->nonce = wire_nonce;
    result->asic_nr = asic_nr;
    result->core_id = core_id;
    result->small_core_id = small_core_id;

    return true;
}

bool bm1397_decode_job_result(asic_job_store_t *store,
                              uint16_t address_stride,
                              uint32_t wire_nonce,
                              uint8_t wire_chip_slot,
                              task_result *result)
{
    if (address_stride == 0 || result == NULL) {
        return false;
    }

    uint8_t slot = bm_decode_wire_job_slot(wire_chip_slot, BM1397_MIDSTATE_BITS);
    uint8_t rx_midstate_index = bm_decode_wire_sub_id(wire_chip_slot, BM1397_MIDSTATE_BITS);

    if (!asic_job_store_lookup(store, slot, &result->job)) {
        return false;
    }

    uint32_t rolled_version = result->job.version;
    for (int i = 0; i < rx_midstate_index; i++) {
        rolled_version = increment_bitmask(rolled_version, result->job.version_mask);
    }

    uint32_t nonce_h = ntohl(wire_nonce);
    uint8_t asic_nr = (uint8_t)(((nonce_h >> 16) & 0xff) / address_stride);
    uint16_t core_id = (uint16_t)((nonce_h >> 24) & 0xff);

    result->rolled_version = rolled_version;
    result->nonce = wire_nonce;
    result->asic_nr = asic_nr;
    result->core_id = core_id;
    result->small_core_id = rx_midstate_index;

    return true;
}

void bm13xx_clear_work(asic_job_store_t *store)
{
    if (store) {
        asic_job_store_invalidate_all(store);
    }
}

void bm13xx_init_job_slots(asic_job_store_t *store, uint16_t capacity)
{
    if (!store || capacity == 0) {
        return;
    }
    if (store->entries != NULL) {
        bm13xx_destroy_job_slots(store);
    }
    asic_job_slot_entry_t *entries = (asic_job_slot_entry_t *)calloc(capacity, sizeof(asic_job_slot_entry_t));
    if (entries == NULL) {
        ESP_LOGE(TAG, "Failed to allocate %u Bitmain job slots", capacity);
        return;
    }
    asic_job_store_init(store, entries, capacity);
}

void bm13xx_destroy_job_slots(asic_job_store_t *store)
{
    if (!store) {
        return;
    }
    asic_job_store_destroy(store);
    if (store->entries != NULL) {
        free(store->entries);
        store->entries = NULL;
    }
}
