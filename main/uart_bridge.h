#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t uart_bridge_init(void);
esp_err_t uart_bridge_command(const char *command, char *response,
                              size_t response_size, uint32_t timeout_ms);
