#ifndef FREQ_GOVERNOR_H_
#define FREQ_GOVERNOR_H_

// Automatic frequency: lowers the ASIC frequency in steps when the chips run
// above the target temperature, and brings it back up to the saved frequency
// once they cool down again. Voltage is never changed and nothing is written
// to flash: the saved frequency is the ceiling, the lowest frequency the ASIC
// supports is the floor.
//
// With automatic fan control the fan does the regulating, so the frequency is
// only lowered once the fan has run at full speed and the chips are still too
// warm. With a fixed fan speed, the frequency regulates the temperature.
//
// Pure logic without ESP-IDF dependencies, so it can be unit tested.

#include <stdbool.h>
#include <stdint.h>

#define FREQ_GOV_STEP_MHZ 25.0f              // one step
#define FREQ_GOV_WINDOW_MS 30000             // temperature and fan are averaged over this window
#define FREQ_GOV_DOWN_ABOVE_C 1.0f           // step down when the average is this far above target
#define FREQ_GOV_DOWN_TWICE_ABOVE_C 3.0f     // two steps at once when this far above target
#define FREQ_GOV_FALLING_C 0.25f             // no step down while the average fell at least this much since
                                             // the last window: the chips react to a step with a delay
#define FREQ_GOV_HOT_READING_C 5.0f          // a single reading this far above target steps down at once
                                             // (automatic fan: only with the fan at full speed)
#define FREQ_GOV_FAST_MS 10000               // ... at most once every 10 s
#define FREQ_GOV_UP_BELOW_C 2.0f             // fixed fan: step up when the average is this far below target
#define FREQ_GOV_FAN_FULL_PERC 99.0f         // automatic fan: counts as full speed from here
#define FREQ_GOV_FAN_HEADROOM_PERC 85.0f     // automatic fan: step up only while the fan averages below this
#define FREQ_GOV_UP_AFTER_CHANGE_MS 180000   // wait 3 min after any change before stepping up
#define FREQ_GOV_UP_AFTER_DOWN_MS 600000     // wait 10 min after a step down before stepping up
#define FREQ_GOV_UP_MAX_ERROR_PCT 3.0f       // no step up while the ASIC error rate is at or above this
#define FREQ_GOV_VR_HOT_C 85.0f              // a hot voltage regulator steps down at once
#define FREQ_GOV_VR_UP_MAX_C 75.0f           // no step up while the voltage regulator is at or above this

typedef enum
{
    FREQ_GOV_OFF = 0,
    FREQ_GOV_FULL,      // running at the saved frequency
    FREQ_GOV_REDUCED,   // running below the saved frequency
    FREQ_GOV_AT_FLOOR,  // at the lowest frequency and still above target
} freq_gov_state_t;

typedef struct
{
    float ceiling_mhz; // the saved frequency
    float floor_mhz;   // the lowest frequency the ASIC supports
    float target_c;    // target temperature
    bool fan_auto;     // automatic fan control is on
} freq_gov_limits_t;

typedef struct
{
    int64_t now_ms;
    float chip_temp_c; // hottest chip; <= 0 = no valid reading
    float vr_temp_c;   // voltage regulator; <= 0 = not available
    float fan_perc;
    float error_pct;
} freq_gov_input_t;

typedef struct
{
    bool active;
    float freq_mhz;
    float last_ceiling_mhz;
    freq_gov_state_t state;
    const char * reason; // why the last change was made
    float window_avg_c;  // average of the last completed window
    float prev_avg_c;    // the window before that; 0 = none
    float temp_sum;
    float fan_sum;
    int samples;
    int64_t window_start_ms;
    int64_t last_change_ms;
    int64_t last_down_ms;
} freq_governor_t;

// Starts at the saved frequency.
void freq_governor_start(freq_governor_t * gov, const freq_gov_limits_t * limits, int64_t now_ms);

// Feeds one reading and returns the frequency the ASIC should run at.
float freq_governor_update(freq_governor_t * gov, const freq_gov_limits_t * limits, const freq_gov_input_t * input);

const char * freq_governor_state_name(freq_gov_state_t state);

#endif /* FREQ_GOVERNOR_H_ */
