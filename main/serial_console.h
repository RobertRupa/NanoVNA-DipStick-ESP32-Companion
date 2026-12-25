#pragma once

#include "esp_err.h"
#include "serial_console_settings.h"

esp_err_t serial_console_init(void);
esp_err_t serial_console_start(void);
esp_err_t serial_console_settings_get(serial_console_settings_t *settings);
esp_err_t serial_console_settings_set(
    const serial_console_settings_t *settings);