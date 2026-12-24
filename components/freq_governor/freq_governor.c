#include "freq_governor.h"

#include <string.h>

static float floor_of(const freq_gov_limits_t * limits)
{
    // A saved frequency below the ASIC's lowest (overclock mode allows it) is its own floor.
    return limits->floor_mhz < limits->ceiling_mhz ? limits->floor_mhz : limits->ceiling_mhz;
}

static float clamp(float f, float lo, float hi)
{
    return f < lo ? lo : (f > hi ? hi : f);
}

static void reset_window(freq_governor_t * gov, int64_t now_ms)
{
    gov->temp_sum = 0;
    gov->fan_sum = 0;
    gov->samples = 0;
    gov->window_start_ms = now_ms;
}

static void set_freq(freq_governor_t * gov, float to, const char * reason, int64_t now_ms)
{
    if (to < gov->freq_mhz) {
        gov->last_down_ms = now_ms;
    }
    gov->freq_mhz = to;
    gov->reason = reason;
    gov->last_change_ms = now_ms;
}

static void update_state(freq_governor_t * gov, const freq_gov_limits_t * limits, float lo)
{
    if (gov->freq_mhz >= limits->ceiling_mhz) {
        gov->state = FREQ_GOV_FULL;
    } else if (gov->freq_mhz <= lo && gov->window_avg_c > limits->target_c + FREQ_GOV_DOWN_ABOVE_C) {
        gov->state = FREQ_GOV_AT_FLOOR;
    } else {
        gov->state = FREQ_GOV_REDUCED;
    }
}

void freq_governor_start(freq_governor_t * gov, const freq_gov_limits_t * limits, int64_t now_ms)
{
    memset(gov, 0, sizeof(*gov));
    gov->active = true;
    gov->freq_mhz = limits->ceiling_mhz;
    gov->last_ceiling_mhz = limits->ceiling_mhz;
    gov->state = FREQ_GOV_FULL;
    gov->reason = "start";
    gov->last_change_ms = now_ms - FREQ_GOV_UP_AFTER_CHANGE_MS; // starting is not a change: no waits apply
    gov->last_down_ms = now_ms - FREQ_GOV_UP_AFTER_DOWN_MS;
    reset_window(gov, now_ms);
}

float freq_governor_update(freq_governor_t * gov, const freq_gov_limits_t * limits, const freq_gov_input_t * in)
{
    float lo = floor_of(limits);
    float hi = limits->ceiling_mhz;
    int64_t now = in->now_ms;

    // A newly saved frequency is the user's choice: go straight to it.
    if (hi != gov->last_ceiling_mhz) {
        gov->last_ceiling_mhz = hi;
        set_freq(gov, hi, "new setting", now);
        gov->last_down_ms = now - FREQ_GOV_UP_AFTER_DOWN_MS;
        gov->window_avg_c = 0;
        gov->prev_avg_c = 0;
        update_state(gov, limits, lo);
        reset_window(gov, now);
    }
    gov->freq_mhz = clamp(gov->freq_mhz, lo, hi);

    float t = in->chip_temp_c;
    bool vr_known = in->vr_temp_c > 0;

    // A hot voltage regulator, or a hot chip reading (with automatic fan control: once the fan is at
    // full speed), steps down at once without waiting for the window.
    bool chip_hot = t > 0 && t >= limits->target_c + FREQ_GOV_HOT_READING_C
                    && (!limits->fan_auto || in->fan_perc >= FREQ_GOV_FAN_FULL_PERC);
    bool hot = chip_hot || (vr_known && in->vr_temp_c >= FREQ_GOV_VR_HOT_C);
    if (hot && gov->freq_mhz > lo && now - gov->last_change_ms >= FREQ_GOV_FAST_MS) {
        set_freq(gov, clamp(gov->freq_mhz - FREQ_GOV_STEP_MHZ, lo, hi), vr_known && in->vr_temp_c >= FREQ_GOV_VR_HOT_C ? "regulator hot" : "hot", now);
        update_state(gov, limits, lo);
        reset_window(gov, now);
        return gov->freq_mhz;
    }

    if (t > 0) {
        gov->temp_sum += t;
        gov->fan_sum += in->fan_perc;
        gov->samples++;
    }

    if (now - gov->window_start_ms < FREQ_GOV_WINDOW_MS) {
        return gov->freq_mhz;
    }

    if (gov->samples > 0) {
        float avg = gov->temp_sum / gov->samples;
        float fan = gov->fan_sum / gov->samples;
        float prev = gov->window_avg_c;
        gov->prev_avg_c = prev;
        gov->window_avg_c = avg;

        bool warm = avg > limits->target_c + FREQ_GOV_DOWN_ABOVE_C;
        // Already cooling after the last step: give it time before stepping again
        bool falling = prev > 0 && avg <= prev - FREQ_GOV_FALLING_C;
        bool fan_maxed = !limits->fan_auto || fan >= FREQ_GOV_FAN_FULL_PERC;
        bool cool = limits->fan_auto
                        ? (fan < FREQ_GOV_FAN_HEADROOM_PERC && !warm)
                        : (avg < limits->target_c - FREQ_GOV_UP_BELOW_C);
        bool may_go_up = now - gov->last_change_ms >= FREQ_GOV_UP_AFTER_CHANGE_MS
                         && now - gov->last_down_ms >= FREQ_GOV_UP_AFTER_DOWN_MS
                         && in->error_pct < FREQ_GOV_UP_MAX_ERROR_PCT
                         && (!vr_known || in->vr_temp_c < FREQ_GOV_VR_UP_MAX_C);

        if (warm && fan_maxed && !falling && gov->freq_mhz > lo) {
            float step = avg > limits->target_c + FREQ_GOV_DOWN_TWICE_ABOVE_C ? 2 * FREQ_GOV_STEP_MHZ : FREQ_GOV_STEP_MHZ;
            set_freq(gov, clamp(gov->freq_mhz - step, lo, hi), "warm", now);
        } else if (cool && may_go_up && gov->freq_mhz < hi) {
            set_freq(gov, clamp(gov->freq_mhz + FREQ_GOV_STEP_MHZ, lo, hi), "cool", now);
        }
        update_state(gov, limits, lo);
    }

    reset_window(gov, now);
    return gov->freq_mhz;
}

const char * freq_governor_state_name(freq_gov_state_t state)
{
    switch (state) {
        case FREQ_GOV_FULL: return "full";
        case FREQ_GOV_REDUCED: return "reduced";
        case FREQ_GOV_AT_FLOOR: return "at floor";
        default: return "off";
    }
}
