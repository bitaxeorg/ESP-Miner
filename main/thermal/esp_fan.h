#ifndef ESP_FAN_H_
#define ESP_FAN_H_

#include <stdint.h>
#include "esp_err.h"
#include "device_pins.h"

// Fan driven directly from the ESP32: LEDC PWM out, tach pulses counted with PCNT.
esp_err_t ESP_FAN_init(const FanPins * pins);
// percent is 0.0 to 1.0 of fan speed; any output inversion is handled here.
esp_err_t ESP_FAN_set_fan_speed(float percent);
uint16_t ESP_FAN_get_fan_speed(void);

#endif /* ESP_FAN_H_ */
