#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
  uint32_t voltage_mv;
  bool battery_present;
} battery_status_t;

esp_err_t battery_monitor_init(void);
esp_err_t battery_monitor_read(battery_status_t *status);