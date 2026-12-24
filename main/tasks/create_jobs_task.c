#include <sys/time.h>
#include <limits.h>
#include <inttypes.h>
#include <stdio.h>

#include "global_state.h"
#include "esp_log.h"
#include "mining.h"
#include "miner_job.h"
#include "string.h"
#include "esp_timer.h"

#include "asic.h"
#include "asic_common.h"
#include "create_jobs_task.h"
#include "system.h"
#include "utils.h"

static const char *TAG = "create_jobs_task";

#define MIN_JOB_RUNTIME_MS 1000

typedef struct {
    asic_job_t active_asic_job;
    miner_job_t *current_work;
    uint64_t extranonce_2;
    uint32_t current_version_mask;
    uint32_t effective_hw_mask;
    uint32_t sw_versions_rolled;
    uint64_t last_send_time_us;
    uint64_t last_cycle_time_us;
    bool version_mask_initialized;
    bool current_work_sent;
    bool current_work_decoded;
    bool need_build;
    bool exhausted;
} job_scheduler_state_t;

static void send_asic_job(GlobalState *GLOBAL_STATE, const miner_job_t *miner_job,
                          const asic_job_t *job, uint32_t hw_version_mask)
{
    if (!GLOBAL_STATE->ASIC_initalized) {
        ESP_LOGW(TAG, "ASIC not initialized, skipping job send");
        return;
    }

    asic_job_t next_job = *job;
    next_job.hw_version_mask = hw_version_mask;
    next_job.ntime = miner_job->ntime;
    next_job.nbits = miner_job->nbits;
    memcpy(next_job.pool_target, miner_job->pool_target, sizeof(next_job.pool_target));

    ASIC_send_job(GLOBAL_STATE, &next_job);
}

static TickType_t compute_wait_ticks(const GlobalState *GLOBAL_STATE,
                                     const job_scheduler_state_t *sched,
                                     int job_interval_ms,
                                     uint64_t now_us)
{
    if (sched->current_work == NULL || sched->exhausted) {
        return portMAX_DELAY;
    }

    if (!GLOBAL_STATE->ASIC_initalized) {
        return pdMS_TO_TICKS(100);
    }

    if (!sched->current_work_sent) {
        if (sched->last_send_time_us == 0 || job_interval_ms <= 0) {
            return 0;
        }
        int throttle_ms = (job_interval_ms < MIN_JOB_RUNTIME_MS) ? job_interval_ms : MIN_JOB_RUNTIME_MS;
        int64_t elapsed_ms = (int64_t)((now_us - sched->last_send_time_us) / 1000ULL);
        int64_t remaining_ms = (int64_t)throttle_ms - elapsed_ms;
        return (remaining_ms > 0) ? pdMS_TO_TICKS((uint32_t)remaining_ms) : 0;
    }

    if (job_interval_ms <= 0) {
        return 0;
    }
    int64_t elapsed_ms = (int64_t)((now_us - sched->last_cycle_time_us) / 1000ULL);
    int64_t remaining_ms = (int64_t)job_interval_ms - elapsed_ms;
    return (remaining_ms > 0) ? pdMS_TO_TICKS((uint32_t)remaining_ms) : 0;
}

static void advance_work_cursor(job_scheduler_state_t *job_scheduler_state,
                                uint32_t hw_version_mask,
                                uint8_t packet_midstates,
                                bool built)
{
    uint32_t sw_mask = job_scheduler_state->current_work->version_mask & ~hw_version_mask;
    uint8_t step = (packet_midstates > 0) ? packet_midstates : 1;

    if (built && sw_mask != 0) {
        for (uint8_t i = 0; i < step; i++) {
            job_scheduler_state->active_asic_job.version = increment_bitmask(job_scheduler_state->active_asic_job.version, sw_mask);
        }
        job_scheduler_state->sw_versions_rolled += step;

        int pop = __builtin_popcount(sw_mask);
        uint64_t max_versions = UINT64_C(1) << pop;
        if ((uint64_t)job_scheduler_state->sw_versions_rolled < max_versions) {
            return;
        }

        job_scheduler_state->sw_versions_rolled = 0;
        job_scheduler_state->active_asic_job.version = job_scheduler_state->current_work->version;
    }

    if (miner_job_is_rollable(job_scheduler_state->current_work)) {
        job_scheduler_state->extranonce_2++;
        job_scheduler_state->need_build = true;
    } else if (built) {
        job_scheduler_state->exhausted = true;
    }
}

static void clear_mining_fault(GlobalState *GLOBAL_STATE)
{
    GLOBAL_STATE->SYSTEM_MODULE.mining_fault = false;
    GLOBAL_STATE->SYSTEM_MODULE.mining_fault_msg[0] = '\0';
}

static void apply_work_version_mask(GlobalState *GLOBAL_STATE, job_scheduler_state_t *sched)
{
    uint32_t pool_mask = sched->current_work->version_mask;
    uint32_t hw_mask = 0;
    bool degraded = asic_resolve_version_mask(
        pool_mask,
        GLOBAL_STATE->DEVICE_CONFIG.family.asic.hw_version_mask,
        GLOBAL_STATE->DEVICE_CONFIG.family.asic.small_core_count,
        GLOBAL_STATE->DEVICE_CONFIG.family.asic.core_count,
        GLOBAL_STATE->DEVICE_CONFIG.family.asic.packet_midstates,
        &hw_mask);
    sched->effective_hw_mask = hw_mask;

    bool mask_changed = !sched->version_mask_initialized || (pool_mask != sched->current_version_mask);
    if (mask_changed) {
        ESP_LOGI(TAG, "Set chip version rolls %i (mask %08" PRIx32 ", hw %08" PRIx32 ")",
                 (int)(hw_mask >> 13), pool_mask, hw_mask);
        ASIC_set_version_mask(GLOBAL_STATE, hw_mask);
        sched->current_version_mask = pool_mask;
        sched->version_mask_initialized = true;
    }

    if (!degraded) {
        clear_mining_fault(GLOBAL_STATE);
        return;
    }

    const char *asic_name = GLOBAL_STATE->DEVICE_CONFIG.family.asic.name ? GLOBAL_STATE->DEVICE_CONFIG.family.asic.name : "ASIC";
    if (!GLOBAL_STATE->SYSTEM_MODULE.mining_fault || mask_changed) {
        ESP_LOGW(TAG, "Pool version mask %08" PRIx32 " (effective hw %08" PRIx32 ") is too narrow or fragmented for %s; ASIC will produce duplicate work",
                 pool_mask, hw_mask, asic_name);
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.mining_fault_msg,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.mining_fault_msg),
                 "Pool version mask %08" PRIx32 " is too narrow or fragmented for %s",
                 pool_mask, asic_name);
    }
    GLOBAL_STATE->SYSTEM_MODULE.mining_fault = true;
}

void create_jobs_task(void *pvParameters)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)pvParameters;

    // active_jobs slots are zeroed by SYSTEM_init_system(),
    // before any task that touches them can run.

    job_scheduler_state_t job_scheduler_state = {
        .need_build = true,
    };

    uint32_t default_hw_mask = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hw_version_mask;
    int initial_interval_ms = (int)ASIC_get_asic_job_frequency_ms(GLOBAL_STATE, default_hw_mask);
    ESP_LOGI(TAG, "ASIC Job Interval: %d ms", initial_interval_ms);
    ESP_LOGI(TAG, "ASIC Ready!");

    while (1) {
        uint32_t active_hw_mask = job_scheduler_state.version_mask_initialized
                                  ? job_scheduler_state.effective_hw_mask
                                  : default_hw_mask;
        int job_interval_ms = (int)ASIC_get_asic_job_frequency_ms(GLOBAL_STATE, active_hw_mask);

        uint64_t wait_start_us = esp_timer_get_time();
        TickType_t wait_ticks = compute_wait_ticks(GLOBAL_STATE, &job_scheduler_state, job_interval_ms, wait_start_us);
        uint32_t slot_notify = 0;
        BaseType_t notified = xTaskNotifyWait(0, ULONG_MAX, &slot_notify, wait_ticks);

        if (!GLOBAL_STATE->ASIC_initalized) {
            job_scheduler_state.current_version_mask = 0;
            job_scheduler_state.effective_hw_mask = 0;
            job_scheduler_state.version_mask_initialized = false;
            job_scheduler_state.current_work_sent = false;
            job_scheduler_state.exhausted = false;
            job_scheduler_state.last_send_time_us = 0;
            clear_mining_fault(GLOBAL_STATE);
        }

        if (notified == pdTRUE) {
            if (slot_notify == CREATE_JOBS_NOTIFY_CLEAR_WORK) {
                ESP_LOGI(TAG, "Work Cleared");
                job_scheduler_state.current_work = NULL;
                job_scheduler_state.current_work_sent = false;
                job_scheduler_state.current_work_decoded = false;
                job_scheduler_state.exhausted = false;
                job_scheduler_state.last_send_time_us = 0;
                clear_mining_fault(GLOBAL_STATE);
                continue;
            }

            if (slot_notify == CREATE_JOBS_NOTIFY_REFRESH) {
                if (job_scheduler_state.current_work == NULL) {
                    continue;
                }
                job_scheduler_state.exhausted = false;
            } else {
                miner_job_t *new_work = POOL_resolve_notified_job(GLOBAL_STATE, slot_notify);
                if (!new_work) {
                    continue;
                }

                bool asic_working = (job_scheduler_state.current_work != NULL) && (job_scheduler_state.last_send_time_us != 0);
                if (!asic_working) {
                    job_scheduler_state.last_send_time_us = 0;
                }

                bool same_job = !new_work->clean_jobs &&
                                job_scheduler_state.current_work != NULL &&
                                job_scheduler_state.current_work->type == new_work->type &&
                                job_scheduler_state.current_work->pool_id == new_work->pool_id &&
                                strcmp(job_scheduler_state.current_work->job_id, new_work->job_id) == 0;

                ESP_LOGI(TAG, "New Work Activated %s (type %d)", new_work->job_id, new_work->type);
                job_scheduler_state.current_work = new_work;
                GLOBAL_STATE->active_job_slot_idx = (uint8_t)(slot_notify % MINER_JOB_POOL_SIZE);
                job_scheduler_state.current_work_sent = false;
                job_scheduler_state.current_work_decoded = same_job && job_scheduler_state.current_work_decoded;
                if (!same_job) {
                    job_scheduler_state.sw_versions_rolled = 0;
                    job_scheduler_state.extranonce_2 = 0;
                } else if (job_scheduler_state.sw_versions_rolled != 0) {
                    job_scheduler_state.sw_versions_rolled = 0;
                    if (miner_job_is_rollable(new_work)) {
                        job_scheduler_state.extranonce_2++;
                    }
                }
                job_scheduler_state.need_build = true;
                job_scheduler_state.exhausted = false;

                if (!new_work->clean_jobs && asic_working && job_interval_ms > 0) {
                    int throttle_ms = (job_interval_ms < MIN_JOB_RUNTIME_MS) ? job_interval_ms : MIN_JOB_RUNTIME_MS;
                    int64_t elapsed_ms = (int64_t)((esp_timer_get_time() - job_scheduler_state.last_send_time_us) / 1000ULL);
                    if (elapsed_ms < (int64_t)throttle_ms) {
                        continue;
                    }
                }
            }
        } else {
            if (job_scheduler_state.current_work == NULL) {
                job_scheduler_state.current_work_sent = false;
                job_scheduler_state.current_work_decoded = false;
                job_scheduler_state.exhausted = false;
                job_scheduler_state.last_send_time_us = 0;
                continue;
            }
            if (job_scheduler_state.exhausted) {
                continue;
            }
        }

        if (!job_scheduler_state.current_work_sent && GLOBAL_STATE->ASIC_initalized) {
            apply_work_version_mask(GLOBAL_STATE, &job_scheduler_state);
        }

        int64_t work_start_us = !job_scheduler_state.current_work_decoded ? esp_timer_get_time() : 0;
        bool built = false;
        if (job_scheduler_state.need_build) {
            if (mining_build_asic_job(job_scheduler_state.current_work, job_scheduler_state.extranonce_2, job_scheduler_state.current_work->version, &job_scheduler_state.active_asic_job)) {
                built = true;
                job_scheduler_state.need_build = false;
            } else {
                ESP_LOGE(TAG, "Failed to build ASIC job");
            }
        } else {
            built = true;
        }

        if (built) {
            send_asic_job(GLOBAL_STATE, job_scheduler_state.current_work,
                          &job_scheduler_state.active_asic_job,
                          job_scheduler_state.effective_hw_mask);
        }

        uint64_t cycle_done_us = esp_timer_get_time();
        job_scheduler_state.last_cycle_time_us = cycle_done_us;
        if (built && GLOBAL_STATE->ASIC_initalized) {
            job_scheduler_state.last_send_time_us = cycle_done_us;
        }

        if (!job_scheduler_state.current_work_decoded) {
            int64_t asic_done_us = (int64_t)cycle_done_us;
            SYSTEM_decode_and_apply_coinbase(GLOBAL_STATE, job_scheduler_state.current_work);
            int64_t decode_done_us = esp_timer_get_time();
            if (job_scheduler_state.current_work->type == JOB_TYPE_V1) {
                float rx_ms = job_scheduler_state.current_work->rx_time_us / 1000.0f;
                float parse_ms = job_scheduler_state.current_work->parse_time_us / 1000.0f;
                float asic_ms = (asic_done_us - work_start_us) / 1000.0f;
                float coinbase_ms = (decode_done_us - asic_done_us) / 1000.0f;
                float total_ms = parse_ms + asic_ms + coinbase_ms;
                ESP_LOGI(TAG, "mining.notify (%s) processed in %.2f ms (parse: %.2f ms, job+asic: %.2f ms, coinbase: %.2f ms, rx: %.2f ms)",
                         job_scheduler_state.current_work->job_id, total_ms, parse_ms, asic_ms, coinbase_ms, rx_ms);
            }
            job_scheduler_state.current_work_decoded = true;
        }

        if (GLOBAL_STATE->ASIC_initalized) {
            job_scheduler_state.current_work_sent = true;

            advance_work_cursor(&job_scheduler_state,
                                job_scheduler_state.effective_hw_mask,
                                GLOBAL_STATE->DEVICE_CONFIG.family.asic.packet_midstates,
                                built);
        }
    }
}
