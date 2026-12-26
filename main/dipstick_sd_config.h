#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DIPSTICK_SD_CONFIG_MAX_BYTES 1024U
#define DIPSTICK_SD_CONFIG_SSID_MAX_LENGTH 32U
#define DIPSTICK_SD_CONFIG_PASSWORD_MAX_LENGTH 63U

typedef struct {
  bool have_wifi;
  char ssid[DIPSTICK_SD_CONFIG_SSID_MAX_LENGTH + 1];
  char password[DIPSTICK_SD_CONFIG_PASSWORD_MAX_LENGTH + 1];
  bool have_uart_baud;
  uint32_t uart_baud;
} dipstick_sd_config_t;

bool dipstick_sd_config_parse(const uint8_t *data, size_t length,
                              dipstick_sd_config_t *config);