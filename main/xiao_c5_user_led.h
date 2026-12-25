#pragma once

#include <stdbool.h>

#include "esp_err.h"

esp_err_t xiao_c5_user_led_init(void);
esp_err_t xiao_c5_user_led_set(bool enabled);
esp_err_t xiao_c5_user_led_get(bool *enabled);