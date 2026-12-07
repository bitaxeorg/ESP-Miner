#include "bm_job_packet.h"
#include "bm1373.h"

#include "crc.h"
#include "global_state.h"
#include "serial.h"
#include "utils.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "frequency_transition_bmXX.h"
#include "pll.h"

#include <arpa/inet.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BM1372_CHIP_ID 0x1372
#define BM1373_CHIP_ID_ALIAS 0x1373
#define BM1372_CHIP_ID_RESPONSE_LENGTH 9

#define BM1372_REGISTER_PLL0_PARAMETER 0x08
#define BM1372_REGISTER_HASH_COUNTING_NUMBER 0x10
#define BM1372_REGISTER_TICKET_MASK 0x14
#define BM1372_REGISTER_MISC_CONTROL 0x18
#define BM1372_REGISTER_MISC_CONTROL_ADD 0x19
#define BM1372_REGISTER_FAST_UART_CONFIGURATION 0x28
#define BM1372_REGISTER_CORE_COMMAND 0x3C
#define BM1372_REGISTER_ANALOG_MUX_CONTROL 0x54
#define BM1372_REGISTER_IO_DRIVER_STRENGTH 0x58
#define BM1372_REGISTER_ROSC_PAD_DISABLE 0x68
#define BM1372_REGISTER_SOFT_RESET_CONTROL 0xA8
#define BM1372_REGISTER_TEMPSENSOR_CTRL0 0xB2
#define BM1372_REGISTER_TEMPSENSOR_DATA0 0xB3
#define BM1372_REGISTER_VERSION_ROLLING 0xA4
#define BM1372_REGISTER_AUTO_WORK_CONFIGURATION 0xC4

#define BM1372_CORE_REGISTER_CLOCK_DELAY_CTRL 0x00
#define BM1372_CORE_REGISTER_CORE_ENABLE 0x02
#define BM1372_CORE_REGISTER_CLOCK_SELECT_CTRL 0x0B
#define BM1372_CORE_REGISTER_NONCE_BIN_OVERFLOW_CTRL 0x0D

#define BM1372_SOFT_RESET_FAST 0xF00701F0
#define BM1372_RNO_ENABLE 0xFF00C100
#define BM1372_CRR_DISABLE 0x00000000
#define BM1372_CLOCK_SELECT 0x00
#define BM1372_CLOCK_DELAY_PWTH6_CCDLY2 0x5A
#define BM1372_CORE_ENABLE 0xAA
#define BM1372_NONCE_BIN_OVERFLOW_DISABLE 0x04
#define BM1372_IO_DRIVER_STRENGTH_DEFAULT 0x00011111
#define BM1372_IO_DRIVER_STRENGTH_DOMAIN_END 0x0001F111
#define BM1372_ROSC_PAD_DISABLE 0x5AA55AA5
#define BM1372_ANALOG_MUX_TEMPERATURE_DIODE 0x00000002
#define BM1372_AUTO_WORK_CONFIGURATION 0x00000000
#define BM1372_FAST_UART_3M 0x80000000

#define BM1372_ASIC_BAUD 3000000
#define BM1372_WRITE_RETRIES 3
#define BM1372_WRITE_RETRY_DELAY_MS 50
#define BM1372_INIT_STEP_DELAY_MS 10
#define BM1372_FAST_RESET_DELAY_MS 20

#define BM1372_MAX_CHIPS 16
#define BM1372_TEMP_DONE 0x80000000U
#define BM1372_TEMP_ERROR 0x40000000U
#define BM1372_TEMP_MAX_AGE_US 5000000ULL

#define TYPE_JOB 0x20
#define TYPE_CMD 0x40

#define GROUP_SINGLE 0x00
#define GROUP_ALL 0x10

#define CMD_SETADDRESS 0x00
#define CMD_WRITE 0x01
#define CMD_READ 0x02
#define CMD_INACTIVE 0x03

static const register_type_t REGISTER_MAP[256] = {
    [BM13XX_REG_ERROR_COUNT]    = REGISTER_ERROR_COUNT,
    [BM13XX_REG_DOMAIN_0_COUNT] = REGISTER_DOMAIN_0_COUNT,
    [BM13XX_REG_DOMAIN_1_COUNT] = REGISTER_DOMAIN_1_COUNT,
    [BM13XX_REG_DOMAIN_2_COUNT] = REGISTER_DOMAIN_2_COUNT,
    [BM13XX_REG_DOMAIN_3_COUNT] = REGISTER_DOMAIN_3_COUNT,
    [BM13XX_REG_DOMAIN_4_COUNT] = REGISTER_DOMAIN_4_COUNT,
    [BM13XX_REG_DOMAIN_5_COUNT] = REGISTER_DOMAIN_5_COUNT,
    [BM13XX_REG_DOMAIN_6_COUNT] = REGISTER_DOMAIN_6_COUNT,
    [BM13XX_REG_DOMAIN_7_COUNT] = REGISTER_DOMAIN_7_COUNT,
    [BM13XX_REG_TOTAL_COUNT]    = REGISTER_TOTAL_COUNT,
};

typedef struct __attribute__((__packed__))
{
    uint32_t nonce;
    uint8_t midstate_num;
    uint8_t chip_slot;
    uint16_t version;
} bm1373_asic_result_job_t;

typedef struct __attribute__((__packed__))
{
    uint32_t value;
    uint8_t asic_address;
    uint8_t register_address;
    uint16_t : 16;
} bm1373_asic_result_cmd_t;

typedef struct __attribute__((__packed__))
{
    uint16_t preamble;
    union {
        bm1373_asic_result_job_t job;
        bm1373_asic_result_cmd_t cmd;
    };
    uint8_t crc             : 5;
    uint8_t                 : 2;
    uint8_t is_job_response : 1;
} bm1373_asic_result_t;

static const char * TAG = "bm1372/73";

static task_result result;

static uint16_t address_stride;
static uint8_t detected_chip_count;
static uint8_t detected_voltage_domains;
static bool frequency_write_failed;

static struct {
    uint32_t data;
    uint64_t timestamp_us;
} die_sensors[BM1372_MAX_CHIPS];
static pthread_mutex_t die_sensor_lock = PTHREAD_MUTEX_INITIALIZER;
// Set per board at init. When false the driver sends and handles nothing for the temperature sensor.
static bool die_temperature_enabled;

float BM1373_get_die_temperature(uint8_t asic_nr, uint64_t now_us)
{
    if (asic_nr >= detected_chip_count || asic_nr >= BM1372_MAX_CHIPS) {
        return NAN;
    }
    pthread_mutex_lock(&die_sensor_lock);
    uint32_t data = die_sensors[asic_nr].data;
    uint64_t timestamp_us = die_sensors[asic_nr].timestamp_us;
    pthread_mutex_unlock(&die_sensor_lock);
    if (!timestamp_us || now_us < timestamp_us || now_us - timestamp_us > BM1372_TEMP_MAX_AGE_US ||
        !(data & BM1372_TEMP_DONE) || (data & BM1372_TEMP_ERROR)) {
        return NAN;
    }
    // Low 16 bits are the sensor code; same conversion as the stock firmware.
    return (float)((data & 0xFFFF) * (683.254 / 4096.0) - 289.18);
}

float BM1373_get_hottest_die_temperature(uint8_t chip_count, uint64_t now_us)
{
    if (!chip_count || chip_count != detected_chip_count) {
        return NAN;
    }
    float hottest = -INFINITY;
    for (uint8_t chip = 0; chip < chip_count; chip++) {
        float temperature = BM1373_get_die_temperature(chip, now_us);
        if (!isfinite(temperature)) {
            return NAN;
        }
        hottest = fmaxf(hottest, temperature);
    }
    return hottest;
}

/// @brief
/// @param ftdi
/// @param header
/// @param data
/// @param len
static bool _send_BM1373(uint8_t header, const uint8_t * data, uint8_t data_len, bool debug)
{
    packet_type_t packet_type = (header & TYPE_JOB) ? JOB_PACKET : CMD_PACKET;
    uint8_t total_length = (packet_type == JOB_PACKET) ? (data_len + 6) : (data_len + 5);

    if (total_length > 128) {
        ESP_LOGE(TAG, "Packet length %d exceeds maximum buffer size", total_length);
        return false;
    }

    uint8_t buf[128];

    // add the preamble
    buf[0] = 0x55;
    buf[1] = 0xAA;

    // add the header field
    buf[2] = header;

    // add the length field
    buf[3] = (packet_type == JOB_PACKET) ? (data_len + 4) : (data_len + 3);

    // add the data
    memcpy(buf + 4, data, data_len);

    // add the correct crc type
    if (packet_type == JOB_PACKET) {
        uint16_t crc16_total = crc16_false(buf + 2, data_len + 2);
        buf[4 + data_len] = (crc16_total >> 8) & 0xFF;
        buf[5 + data_len] = crc16_total & 0xFF;
    } else {
        buf[4 + data_len] = crc5(buf + 2, data_len + 2);
    }

    for (uint8_t attempt = 1; attempt <= BM1372_WRITE_RETRIES; attempt++) {
        int bytes_written = SERIAL_send(buf, total_length, debug);
        if (bytes_written == total_length) {
            return true;
        }

        ESP_LOGW(TAG, "ASIC write failed (%d/%u bytes), attempt %u/%u",
                 bytes_written, total_length, attempt, BM1372_WRITE_RETRIES);
        if (attempt < BM1372_WRITE_RETRIES) {
            vTaskDelay(pdMS_TO_TICKS(BM1372_WRITE_RETRY_DELAY_MS));
        }
    }

    ESP_LOGE(TAG, "ASIC write failed after %u attempts", BM1372_WRITE_RETRIES);
    return false;
}

static bool _write_register(uint8_t group, uint8_t chip_address, uint8_t register_address, uint32_t value)
{
    uint8_t command[6] = {
        chip_address,
        register_address,
        (uint8_t)(value >> 24),
        (uint8_t)(value >> 16),
        (uint8_t)(value >> 8),
        (uint8_t)value,
    };

    return _send_BM1373(TYPE_CMD | group | CMD_WRITE, command, sizeof(command), BM1373_SERIALTX_DEBUG);
}

static bool _write_broadcast(uint8_t register_address, uint32_t value)
{
    return _write_register(GROUP_ALL, 0, register_address, value);
}

static bool _write_chip(uint8_t chip_address, uint8_t register_address, uint32_t value)
{
    return _write_register(GROUP_SINGLE, chip_address, register_address, value);
}

static bool _write_core_register(uint8_t core_register, uint8_t value)
{
    uint32_t command = 0x80008000 | ((uint32_t)core_register << 8) | value;
    return _write_broadcast(BM1372_REGISTER_CORE_COMMAND, command);
}

static bool _send_chain_inactive(void)
{
    const uint8_t command[2] = {0x00, 0x00};
    return _send_BM1373(TYPE_CMD | GROUP_ALL | CMD_INACTIVE, command, sizeof(command), BM1373_SERIALTX_DEBUG);
}

static bool _set_chip_address(uint8_t chip_address)
{
    const uint8_t command[2] = {chip_address, 0x00};
    return _send_BM1373(TYPE_CMD | GROUP_SINGLE | CMD_SETADDRESS, command, sizeof(command), BM1373_SERIALTX_DEBUG);
}

void BM1373_set_version_mask(uint32_t version_mask)
{
    uint32_t versions_to_roll = version_mask >> 13;
    uint32_t value = 0x90000000 | (versions_to_roll & 0xFFFF);
    if (!_write_broadcast(BM1372_REGISTER_VERSION_ROLLING, value)) {
        ESP_LOGE(TAG, "Failed to set version mask");
    }
}

bool BM1373_set_hash_counting_number(uint32_t hcn)
{
    if (!_write_broadcast(BM1372_REGISTER_HASH_COUNTING_NUMBER, hcn)) {
        ESP_LOGE(TAG, "Failed to set hash counting number");
        return false;
    }
    return true;
}

float BM1373_send_hash_frequency(float target_freq)
{
    uint8_t fb_divider, refdiv, postdiv1, postdiv2;
    float frequency;

    pll_get_parameters(target_freq, 160, 239, &fb_divider, &refdiv, &postdiv1, &postdiv2, &frequency);

    uint8_t vdo_scale = (fb_divider * FREQ_MULT / refdiv >= 2400) ? 0x50 : 0x40;
    uint8_t postdiv = (((postdiv1 - 1) & 0xf) << 4) | ((postdiv2 - 1) & 0xf);
    uint32_t pll_value = ((uint32_t)vdo_scale << 24) |
                         ((uint32_t)fb_divider << 16) |
                         ((uint32_t)refdiv << 8) |
                         postdiv;

    // Every chip in the Bitaxe chain runs at the same target frequency, so
    // one broadcast sets them all.
    bool success = _write_broadcast(BM1372_REGISTER_PLL0_PARAMETER, pll_value);

    if (!success) {
        frequency_write_failed = true;
        ESP_LOGE(TAG, "Failed to program one or more ASIC PLLs");
    }

    ESP_LOGI(TAG, "Setting Frequency to %g MHz (%g)", target_freq, frequency);

    return frequency;
}

uint8_t BM1373_init(GlobalState * GLOBAL_STATE)
{
    uint8_t expected_chip_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;

    address_stride = 0;
    detected_chip_count = 0;
    detected_voltage_domains = 0;
    frequency_write_failed = false;
    die_temperature_enabled = false;
    pthread_mutex_lock(&die_sensor_lock);
    memset(die_sensors, 0, sizeof(die_sensors));
    pthread_mutex_unlock(&die_sensor_lock);

    // Discover the chain at reset baud before changing any ASIC configuration.
    const uint8_t chip_id_request[2] = {0x00, 0x00};
    if (!_send_BM1373(TYPE_CMD | GROUP_ALL | CMD_READ, chip_id_request,
                      sizeof(chip_id_request), BM1373_SERIALTX_DEBUG)) {
        return 0;
    }

    int chip_counter = count_asic_chips_with_id_alias(expected_chip_count,
                                                      BM1372_CHIP_ID,
                                                      BM1373_CHIP_ID_ALIAS,
                                                      BM1372_CHIP_ID_RESPONSE_LENGTH);
    if (chip_counter != expected_chip_count) {
        ESP_LOGE(TAG, "Expected %u BM1372/BM1373 ASICs, detected %d",
                 expected_chip_count, chip_counter);
        return 0;
    }

    detected_chip_count = chip_counter;
    die_temperature_enabled = GLOBAL_STATE->DEVICE_CONFIG.asic_die_temp;
    detected_voltage_domains = GLOBAL_STATE->DEVICE_CONFIG.family.voltage_domains;
    address_stride = bm_address_stride(GLOBAL_STATE->DEVICE_CONFIG.family.asic.addr_space,
                                       GLOBAL_STATE->DEVICE_CONFIG.family.asic.max_addr_stride,
                                       detected_chip_count);
    if (address_stride == 0) {
        ESP_LOGE(TAG, "Invalid address stride for %u ASICs", detected_chip_count);
        return 0;
    }

    if (!_send_chain_inactive()) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    for (uint8_t chip = 0; chip < detected_chip_count; chip++) {
        if (!_set_chip_address((uint8_t)(chip * address_stride))) {
            return 0;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    // Match the stock BM1372 setup order: nonce overflow, ticket mask, IO,
    // ring-oscillator pads, then UART and the staged core initialization.
    if (!_write_core_register(BM1372_CORE_REGISTER_NONCE_BIN_OVERFLOW_CTRL,
                              BM1372_NONCE_BIN_OVERFLOW_DISABLE)) {
        return 0;
    }

    // TODO: Verify sending ticket mask later

    if (!_write_broadcast(BM1372_REGISTER_IO_DRIVER_STRENGTH,
                          BM1372_IO_DRIVER_STRENGTH_DEFAULT)) {
        return 0;
    }

    uint8_t domains = detected_voltage_domains == 0 ? 1 : detected_voltage_domains;
    for (uint8_t domain = 0; domain < domains; domain++) {
        uint8_t domain_first_chip = (domain * detected_chip_count) / domains;
        uint8_t domain_end_exclusive = ((domain + 1) * detected_chip_count) / domains;
        if (domain_end_exclusive == domain_first_chip) {
            continue;
        }
        uint8_t domain_end_chip = domain_end_exclusive - 1;
        if (!_write_chip((uint8_t)(domain_end_chip * address_stride),
                         BM1372_REGISTER_IO_DRIVER_STRENGTH,
                         BM1372_IO_DRIVER_STRENGTH_DOMAIN_END)) {
            return 0;
        }
    }

    if (!_write_broadcast(BM1372_REGISTER_ROSC_PAD_DISABLE, BM1372_ROSC_PAD_DISABLE)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    ESP_LOGI(TAG, "Setting ASIC UART to %d baud", BM1372_ASIC_BAUD);
    if (!_write_broadcast(BM1372_REGISTER_AUTO_WORK_CONFIGURATION,
                          BM1372_AUTO_WORK_CONFIGURATION) ||
        !_write_broadcast(BM1372_REGISTER_FAST_UART_CONFIGURATION,
                          BM1372_FAST_UART_3M) ||
        SERIAL_set_baud(BM1372_ASIC_BAUD) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to switch BM1372/BM1373 UART to %d baud", BM1372_ASIC_BAUD);
        return 0;
    }
    SERIAL_clear_buffer();
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    if (!_write_broadcast(BM1372_REGISTER_SOFT_RESET_CONTROL, BM1372_SOFT_RESET_FAST)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_FAST_RESET_DELAY_MS));

    if (!_write_broadcast(BM1372_REGISTER_MISC_CONTROL, BM1372_RNO_ENABLE)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    if (!_write_broadcast(BM1372_REGISTER_MISC_CONTROL_ADD, BM1372_CRR_DISABLE)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    if (!_write_core_register(BM1372_CORE_REGISTER_CLOCK_SELECT_CTRL, BM1372_CLOCK_SELECT)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    if (!_write_core_register(BM1372_CORE_REGISTER_CLOCK_DELAY_CTRL,
                              BM1372_CLOCK_DELAY_PWTH6_CCDLY2)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    if (!_write_core_register(BM1372_CORE_REGISTER_CORE_ENABLE, BM1372_CORE_ENABLE)) {
        return 0;
    }
    vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));

    if (!_write_broadcast(BM1372_REGISTER_ANALOG_MUX_CONTROL,
                          BM1372_ANALOG_MUX_TEMPERATURE_DIODE)) {
        return 0;
    }

    // A hardware reset restores the PLL baseline even during a live recovery.
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency = 50.0f;
    do_frequency_transition(GLOBAL_STATE, BM1373_send_hash_frequency);
    if (frequency_write_failed) {
        return 0;
    }

    uint32_t versions_to_roll = BIP320_VERSION_ROLLING_MASK >> 13;
    if (!_write_broadcast(BM1372_REGISTER_VERSION_ROLLING,
                          0x90000000 | (versions_to_roll & 0xFFFF))) {
        ESP_LOGE(TAG, "Failed to configure version rolling");
        return 0;
    }

    return detected_chip_count;
}

int BM1373_set_max_baud(void)
{
    // TODO: Investigate if BM1372/BM1373 baud switch timing can be unified with other ASICs
    // BM1373 UART configuration is performed during BM1373_init.
    return BM1372_ASIC_BAUD;
}

void BM1373_send_work(GlobalState * GLOBAL_STATE, const asic_job_t * next_job)
{
    bm13xx_job_packet_t job;
    bm13xx_build_job_packet(&GLOBAL_STATE->job_store, next_job, &job);
    _send_BM1373((TYPE_JOB | GROUP_SINGLE | CMD_WRITE), (uint8_t *)&job, sizeof(job), BM1373_DEBUG_WORK);
}

task_result * BM1373_process_work(GlobalState * GLOBAL_STATE)
{
    bm1373_asic_result_t asic_result = {0};

    memset(&result, 0, sizeof(task_result));

    if (receive_work((uint8_t *)&asic_result, sizeof(asic_result), &result.timestamp_us) == ESP_FAIL) {
        return NULL;
    }

    if (!asic_result.is_job_response) {
        if (address_stride == 0) {
            return NULL;
        }
        if (die_temperature_enabled && asic_result.cmd.register_address == BM1372_REGISTER_TEMPSENSOR_DATA0) {
            uint8_t asic_nr = asic_result.cmd.asic_address / address_stride;
            if (asic_result.cmd.asic_address % address_stride != 0 ||
                asic_nr >= detected_chip_count || asic_nr >= BM1372_MAX_CHIPS) {
                return NULL;
            }
            uint32_t value = ntohl(asic_result.cmd.value);
            pthread_mutex_lock(&die_sensor_lock);
            bool first_read = !die_sensors[asic_nr].timestamp_us;
            die_sensors[asic_nr].data = value;
            die_sensors[asic_nr].timestamp_us = result.timestamp_us;
            pthread_mutex_unlock(&die_sensor_lock);
            if (first_read) {
                ESP_LOGI(TAG, "ASIC %u temperature register 0x%02x: 0x%08" PRIX32,
                         asic_nr, asic_result.cmd.register_address, value);
            }
            return NULL;
        }
        result.register_type = REGISTER_MAP[asic_result.cmd.register_address];
        if (result.register_type == REGISTER_INVALID) {
            ESP_LOGW(TAG, "Unknown register read: %02x", asic_result.cmd.register_address);
            return NULL;
        }
        result.asic_nr = asic_result.cmd.asic_address / address_stride;
        result.value = ntohl(asic_result.cmd.value);

        return &result;
    }

    if (!bm13xx_decode_job_result(&GLOBAL_STATE->job_store,
                                  BM1373_SMALL_CORE_BITS,
                                  address_stride,
                                  asic_result.job.nonce,
                                  asic_result.job.chip_slot,
                                  asic_result.job.version,
                                  &result)) {
        return NULL;
    }
    uint32_t nonce_h = ntohl(asic_result.job.nonce);
    // 9-bit core ID sits in nonce[31:23] (0..431); 7-bit chip address A[6:0] sits in nonce[22:16]
    result.asic_nr = (uint8_t)(((nonce_h >> 16) & 0x7F) / address_stride);
    result.core_id = (uint16_t)((nonce_h >> 23) & 0x1FF);

    return &result;
}

// TODO: Verify if this works for all ASICs
void BM1373_read_registers(void)
{
    int size = sizeof(REGISTER_MAP) / sizeof(REGISTER_MAP[0]);
    for (int reg = 0; reg < size; reg++) {
        if (REGISTER_MAP[reg] != REGISTER_INVALID) {
            _send_BM1373((TYPE_CMD | GROUP_ALL | CMD_READ), (uint8_t[]){0x00, reg}, 2, BM1373_SERIALTX_DEBUG);
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }

    if (!die_temperature_enabled) {
        return;
    }

    // Start a die temperature conversion on each chip and request the result; the replies are
    // picked up in BM1373_process_work. The control register is write-only, so each stage writes
    // the full value: clock on, run control, load pulse, then run.
    uint8_t chip_count = detected_chip_count < BM1372_MAX_CHIPS ? detected_chip_count : BM1372_MAX_CHIPS;
    static const uint32_t stages[] = {0x40020000, 0x60020000, 0x61020000, 0x70020000};
    bool ready[BM1372_MAX_CHIPS];
    for (uint8_t chip = 0; chip < chip_count; chip++) {
        ready[chip] = true;
    }
    for (size_t stage = 0; stage < sizeof(stages) / sizeof(stages[0]); stage++) {
        for (uint8_t chip = 0; chip < chip_count; chip++) {
            if (ready[chip] && !_write_chip((uint8_t)(chip * address_stride),
                                            BM1372_REGISTER_TEMPSENSOR_CTRL0, stages[stage])) {
                ready[chip] = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(BM1372_INIT_STEP_DELAY_MS));
    }
    for (uint8_t chip = 0; chip < chip_count; chip++) {
        if (ready[chip]) {
            _send_BM1373(TYPE_CMD | GROUP_SINGLE | CMD_READ,
                         (uint8_t[]){(uint8_t)(chip * address_stride), BM1372_REGISTER_TEMPSENSOR_DATA0},
                         2, BM1373_SERIALTX_DEBUG);
        }
    }
}

void BM1373_set_difficulty(uint8_t difficulty_power)
{
    uint8_t difficulty_mask[6];
    get_difficulty_mask(difficulty_power, difficulty_mask);
    _send_BM1373(TYPE_CMD | GROUP_ALL | CMD_WRITE, difficulty_mask,
                 sizeof(difficulty_mask), BM1373_SERIALTX_DEBUG);
}
