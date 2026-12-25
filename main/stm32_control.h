#pragma once

#include <stdbool.h>

#include "esp_err.h"

esp_err_t stm32_control_init(void);
bool stm32_control_available(void);
esp_err_t stm32_control_enter_bootloader(void);
esp_err_t stm32_control_reset_to_application(void);