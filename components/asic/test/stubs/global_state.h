#ifndef TEST_STUB_GLOBAL_STATE_H
#define TEST_STUB_GLOBAL_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "scoreboard.h"
#include "asic_job_slot.h"

/*
 * Shared test view for the real job task and isolated BM13xx driver copies.
 * Only the fields read by those production files belong here.
 */

typedef struct GlobalState {
    void *create_jobs_task_handle;
    volatile uint8_t active_job_slot_idx;
    struct {
        struct {
            uint16_t asic_count;
            uint8_t voltage_domains;
            struct {
                const char *name;
                uint32_t hw_version_mask;
                uint8_t packet_midstates;
                uint16_t difficulty;
                uint16_t core_count;
                uint16_t small_core_count;
                uint16_t addr_space;
                uint16_t max_addr_stride;
                uint16_t default_frequency_mhz;
            } asic;
        } family;
    } DEVICE_CONFIG;
    asic_job_store_t job_store;
    struct {
        float frequency_value;
        float actual_frequency;
        float expected_hashrate;
    } POWER_MANAGEMENT_MODULE;
    bool ASIC_initalized;
    struct {
        float process_time;
        Scoreboard scoreboard;
        uint8_t current_difficulty_power;
        bool mining_fault;
        char mining_fault_msg[96];
    } SYSTEM_MODULE;
    struct {
        bool is_active;
    } SELF_TEST_MODULE;
} GlobalState;

#endif /* TEST_STUB_GLOBAL_STATE_H */
