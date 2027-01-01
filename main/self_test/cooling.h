#pragma once

#include <math.h>
#include <stdbool.h>

// Duty in percent.
#define SELF_TEST_FAN_START 50.0f
#define SELF_TEST_FAN_MIN 20.0f
#define SELF_TEST_FAN_MAX 100.0f
#define SELF_TEST_FAN_INTERVAL_MS 250
#define SELF_TEST_FAN_RESPONSE_MS 2500
#define SELF_TEST_WARMUP_LIMIT_US 30000000ULL

static inline float self_test_control_temp(float first, float second, bool dual)
{
    if (!isfinite(first) || first < 0 || first == 127.0f) return NAN;
    if (!dual) return first;
    if (!isfinite(second) || second < 0 || second == 127.0f) return NAN;
    return fmaxf(first, second);
}

static inline float self_test_fan_step(float current, float requested, float temp, float previous,
                                      float target, float limit)
{
    // Allow 2.5 s for the cooler to respond. Keep 5 C in reserve below shutdown.
    float rise = fmaxf(0.0f, temp - previous) * SELF_TEST_FAN_RESPONSE_MS / SELF_TEST_FAN_INTERVAL_MS;
    if (temp + rise >= fminf(target, limit - 5.0f)) {
        return SELF_TEST_FAN_MAX;
    }

    // Limit decreases to two percentage points per second, including the PID handoff.
    float floor = fmaxf(SELF_TEST_FAN_MIN, current - 2.0f * SELF_TEST_FAN_INTERVAL_MS / 1000.0f);
    return fminf(SELF_TEST_FAN_MAX, fmaxf(floor, requested));
}
