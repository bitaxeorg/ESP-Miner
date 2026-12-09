#ifndef BONANZA_BRIDGE_RESET_H
#define BONANZA_BRIDGE_RESET_H

#include "bonanza_control.h"

esp_err_t bonanza_bridge_reset(gpio_num_t clock, gpio_num_t data);

#endif
