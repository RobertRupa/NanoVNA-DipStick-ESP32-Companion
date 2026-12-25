#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t uart_bridge_init(void);
esp_err_t uart_bridge_command(const char *command, char *response,
                              size_t response_size, uint32_t timeout_ms);
uint32_t uart_bridge_baud(void);
esp_err_t uart_bridge_set_baud(uint32_t baud);
esp_err_t uart_bridge_bootloader_begin(void);
esp_err_t uart_bridge_bootloader_end(uint32_t baud);
esp_err_t uart_bridge_raw_write(const uint8_t *data, size_t length,
                                uint32_t timeout_ms);
esp_err_t uart_bridge_raw_read(uint8_t *data, size_t length,
                               uint32_t timeout_ms);
