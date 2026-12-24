#include "unity.h"
#include "freq_governor.h"

#define TICK_MS 100

static freq_governor_t gov;
static freq_gov_limits_t lim;
static int64_t now;
static float freq;

static void setup(bool fan_auto)
{
    lim = (freq_gov_limits_t) {.ceiling_mhz = 550, .floor_mhz = 400, .target_c = 60, .fan_auto = fan_auto};
    now = 1000000;
    freq_governor_start(&gov, &lim, now);
    freq = 550;
}

// Feeds steady readings for ms milliseconds, one every TICK_MS.
static void run(int64_t ms, float temp, float fan, float err, float vr)
{
    for (int64_t t = 0; t < ms; t += TICK_MS) {
        now += TICK_MS;
        freq_gov_input_t in = {.now_ms = now, .chip_temp_c = temp, .vr_temp_c = vr, .fan_perc = fan, .error_pct = err};
        freq = freq_governor_update(&gov, &lim, &in);
    }
}

TEST_CASE("fixed fan: stays at the saved frequency near target", "[freq_governor]")
{
    setup(false);
    run(10 * 60000, 60.5, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
    TEST_ASSERT_EQUAL(FREQ_GOV_FULL, gov.state);
}

TEST_CASE("fixed fan: one step down when slightly warm, two when warmer", "[freq_governor]")
{
    setup(false);
    run(FREQ_GOV_WINDOW_MS, 62, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    TEST_ASSERT_EQUAL(FREQ_GOV_REDUCED, gov.state);
    run(FREQ_GOV_WINDOW_MS, 64, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(475, freq);
}

TEST_CASE("no further step down while the chips are already cooling", "[freq_governor]")
{
    setup(false);
    run(FREQ_GOV_WINDOW_MS, 62.5, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(FREQ_GOV_WINDOW_MS, 62.2, 100, 1, 50); // falling by 0.3: wait
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(FREQ_GOV_WINDOW_MS, 62.1, 100, 1, 50); // barely falling and still warm: step
    TEST_ASSERT_EQUAL_FLOAT(500, freq);
}

TEST_CASE("never below the floor", "[freq_governor]")
{
    setup(false);
    run(20 * FREQ_GOV_WINDOW_MS, 64, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(400, freq);
    TEST_ASSERT_EQUAL(FREQ_GOV_AT_FLOOR, gov.state);
}

TEST_CASE("a hot reading steps down at once, at most every 10 s", "[freq_governor]")
{
    setup(false);
    run(TICK_MS, 65, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(FREQ_GOV_FAST_MS - 2 * TICK_MS, 65, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(2 * TICK_MS, 65, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(500, freq);
}

TEST_CASE("automatic fan: a hot reading waits for the fan to reach full speed", "[freq_governor]")
{
    setup(true);
    run(TICK_MS, 66, 80, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
    run(TICK_MS, 66, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
}

TEST_CASE("a hot voltage regulator steps down", "[freq_governor]")
{
    setup(false);
    run(TICK_MS, 58, 100, 1, 86);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
}

TEST_CASE("steps back up after the waits, one step per window, up to the saved frequency", "[freq_governor]")
{
    setup(false);
    run(FREQ_GOV_WINDOW_MS, 64, 100, 1, 50); // 500
    TEST_ASSERT_EQUAL_FLOAT(500, freq);
    run(FREQ_GOV_UP_AFTER_DOWN_MS - FREQ_GOV_WINDOW_MS, 55, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(500, freq); // still waiting after the step down
    run(FREQ_GOV_WINDOW_MS, 55, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(FREQ_GOV_UP_AFTER_CHANGE_MS - FREQ_GOV_WINDOW_MS, 55, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq); // 3 min between changes
    run(FREQ_GOV_WINDOW_MS, 55, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
    run(10 * 60000, 55, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq); // never above the saved frequency
    TEST_ASSERT_EQUAL(FREQ_GOV_FULL, gov.state);
}

TEST_CASE("no step up with a high error rate or a warm regulator", "[freq_governor]")
{
    setup(false);
    run(FREQ_GOV_WINDOW_MS, 62, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(20 * 60000, 55, 100, 3.5, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(20 * 60000, 55, 100, 1, 76);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(FREQ_GOV_WINDOW_MS, 55, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
}

TEST_CASE("automatic fan: no step down while the fan still has room", "[freq_governor]")
{
    setup(true);
    run(10 * FREQ_GOV_WINDOW_MS, 62, 80, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
    run(FREQ_GOV_WINDOW_MS, 62, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
}

TEST_CASE("automatic fan: steps up only once the fan is below 85 %", "[freq_governor]")
{
    setup(true);
    run(FREQ_GOV_WINDOW_MS, 62, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(20 * 60000, 60, 95, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(525, freq);
    run(FREQ_GOV_WINDOW_MS, 60, 70, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
}

TEST_CASE("a newly saved frequency is used at once", "[freq_governor]")
{
    setup(false);
    run(FREQ_GOV_WINDOW_MS, 64, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(500, freq);
    lim.ceiling_mhz = 490;
    run(TICK_MS, 59, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(490, freq);
    TEST_ASSERT_EQUAL(FREQ_GOV_FULL, gov.state);
}

TEST_CASE("missing temperature readings change nothing", "[freq_governor]")
{
    setup(false);
    run(10 * FREQ_GOV_WINDOW_MS, -1, 100, 1, 0);
    TEST_ASSERT_EQUAL_FLOAT(550, freq);
}

TEST_CASE("saved frequency below the floor is its own floor", "[freq_governor]")
{
    setup(false);
    lim.ceiling_mhz = 375;
    run(10 * FREQ_GOV_WINDOW_MS, 66, 100, 1, 50);
    TEST_ASSERT_EQUAL_FLOAT(375, freq);
}
