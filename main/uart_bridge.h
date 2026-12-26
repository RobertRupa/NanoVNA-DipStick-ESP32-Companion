#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "uart_console_ring_buffer.h"

#define UART_BRIDGE_CONSOLE_BUFFER_SIZE UART_CONSOLE_RING_BUFFER_CAPACITY

typedef enum {
  UART_BRIDGE_SOURCE_HTTP,
  UART_BRIDGE_SOURCE_USB,
  UART_BRIDGE_SOURCE_TCP,
  UART_BRIDGE_SOURCE_STATUS,
} uart_bridge_source_t;

typedef void (*uart_bridge_activity_callback_t)(void *context, bool busy,
                                                uart_bridge_source_t source);

esp_err_t uart_bridge_init(void);
esp_err_t uart_bridge_command(const char *command, char *response,
                              size_t response_size, uint32_t timeout_ms);
esp_err_t uart_bridge_console_command(const char *command, char *response,
                                      size_t response_size,
                                      uint32_t timeout_ms,
                                      uart_bridge_source_t source);
esp_err_t uart_bridge_status_command(const char *command,
                                     uint32_t timeout_ms);
void uart_bridge_get_activity(bool *busy, uart_bridge_source_t *source);
void uart_bridge_set_activity_callback(
    uart_bridge_activity_callback_t callback, void *context);
esp_err_t uart_bridge_console_read(uint64_t after, uint8_t *buffer,
                                   size_t capacity, size_t *length,
                                   uint64_t *next_cursor);
uint32_t uart_bridge_baud(void);
bool uart_bridge_baud_supported(uint32_t baud);
esp_err_t uart_bridge_set_baud(uint32_t baud);
esp_err_t uart_bridge_set_baud_persistent(uint32_t baud);
esp_err_t uart_bridge_raw_session_acquire(void);
esp_err_t uart_bridge_raw_session_release(void);
esp_err_t uart_bridge_bootloader_acquire(void);
esp_err_t uart_bridge_bootloader_begin(void);
esp_err_t uart_bridge_bootloader_end(uint32_t baud);
esp_err_t uart_bridge_raw_write(const uint8_t *data, size_t length,
                                uint32_t timeout_ms);
esp_err_t uart_bridge_raw_read(uint8_t *data, size_t length,
                               uint32_t timeout_ms);
