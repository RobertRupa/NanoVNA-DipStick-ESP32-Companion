#pragma once

#include <stddef.h>
#include <stdint.h>

#define UART_CONSOLE_RING_BUFFER_CAPACITY 4096U

typedef struct {
  uint8_t data[UART_CONSOLE_RING_BUFFER_CAPACITY];
  uint64_t write_cursor;
} uart_console_ring_buffer_t;

void uart_console_ring_buffer_append(uart_console_ring_buffer_t *ring,
                                     const uint8_t *data, size_t length);
size_t uart_console_ring_buffer_read(const uart_console_ring_buffer_t *ring,
                                     uint64_t after, uint8_t *output,
                                     size_t capacity,
                                     uint64_t *next_cursor);