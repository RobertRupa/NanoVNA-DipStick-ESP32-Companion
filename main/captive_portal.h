#pragma once

#include <stdint.h>

#include "esp_err.h"

esp_err_t captive_portal_init(void);
esp_err_t captive_portal_start(const uint8_t portal_ipv4[4]);
void captive_portal_stop(void);