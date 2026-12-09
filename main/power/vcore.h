#ifndef VCORE_H_
#define VCORE_H_

#include "TPS546.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct GlobalState GlobalState;
typedef struct FamilyConfig FamilyConfig;
typedef struct DeviceConfig DeviceConfig;

typedef struct VcoreDriver {
    esp_err_t (*init)(GlobalState *state);
    esp_err_t (*set_voltage)(GlobalState *state, float volts);
    int16_t (*get_voltage_mv)(GlobalState *state);
    int16_t (*get_voltage_min_mv)(GlobalState *state);
    esp_err_t (*check_fault)(GlobalState *state);
    const char *(*get_fault_string)(GlobalState *state);
    bool asserts_reset_on_shutdown; // A successful zero-voltage request already asserts ASIC reset.
} VcoreDriver;

TPS546_CONFIG VCORE_get_tps546_config(const FamilyConfig *family);
bool VCORE_uses_adc(const DeviceConfig *config);
esp_err_t VCORE_init(GlobalState * GLOBAL_STATE);
bool VCORE_is_initialized(void);
esp_err_t VCORE_set_voltage(GlobalState * GLOBAL_STATE, float core_voltage);
int16_t VCORE_get_voltage_mv(GlobalState * GLOBAL_STATE);
int16_t VCORE_get_voltage_min_mv(GlobalState * GLOBAL_STATE);
esp_err_t VCORE_check_fault(GlobalState * GLOBAL_STATE);
const char* VCORE_get_fault_string(GlobalState * GLOBAL_STATE);
uint8_t VCORE_get_phase_count(GlobalState * GLOBAL_STATE);

#endif /* VCORE_H_ */
