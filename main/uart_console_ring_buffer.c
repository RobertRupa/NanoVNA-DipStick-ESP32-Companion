#include "uart_console_ring_buffer.h"

void uart_console_ring_buffer_append(uart_console_ring_buffer_t *ring,
                                     const uint8_t *data, size_t length)
{
  if (ring == NULL || (data == NULL && length != 0))
    return;
  for (size_t i = 0; i < length; i++) {
    ring->data[ring->write_cursor % sizeof(ring->data)] = data[i];
    ring->write_cursor++;
  }
}

size_t uart_console_ring_buffer_read(const uart_console_ring_buffer_t *ring,
                                     uint64_t after, uint8_t *output,
                                     size_t capacity,
                                     uint64_t *next_cursor)
{
  if (ring == NULL || output == NULL || capacity == 0 || next_cursor == NULL)
    return 0;

  uint64_t oldest = ring->write_cursor > sizeof(ring->data)
                      ? ring->write_cursor - sizeof(ring->data) : 0;
  uint64_t cursor = after < oldest ? oldest : after;
  if (cursor > ring->write_cursor)
    cursor = ring->write_cursor;
  size_t available = (size_t)(ring->write_cursor - cursor);
  size_t count = available < capacity ? available : capacity;
  for (size_t i = 0; i < count; i++)
    output[i] = ring->data[(cursor + i) % sizeof(ring->data)];
  *next_cursor = cursor + count;
  return count;
}