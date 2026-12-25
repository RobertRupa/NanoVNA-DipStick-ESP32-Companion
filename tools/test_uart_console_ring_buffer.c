#include "../main/uart_console_ring_buffer.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
  uart_console_ring_buffer_t ring = {0};
  uint8_t output[UART_CONSOLE_RING_BUFFER_CAPACITY];
  uint64_t cursor = 0;
  static const uint8_t first[] = "STM32 output\r\n";
  size_t length = uart_console_ring_buffer_read(&ring, 0, output,
                                                sizeof(output), &cursor);
  if (length != 0 || cursor != 0) {
    fputs("empty ring buffer should return no data\n", stderr);
    return 1;
  }

  uart_console_ring_buffer_append(&ring, first, sizeof(first) - 1);
  length = uart_console_ring_buffer_read(&ring, 0, output, sizeof(output),
                                         &cursor);
  if (length != sizeof(first) - 1 || cursor != length ||
      memcmp(output, first, length) != 0) {
    fputs("ring buffer did not return appended data in order\n", stderr);
    return 1;
  }

  ring = (uart_console_ring_buffer_t){0};
  uint8_t overflow[UART_CONSOLE_RING_BUFFER_CAPACITY + 4];
  for (size_t i = 0; i < sizeof(overflow); i++)
    overflow[i] = (uint8_t)i;
  uart_console_ring_buffer_append(&ring, overflow, sizeof(overflow));
  length = uart_console_ring_buffer_read(&ring, 0, output, sizeof(output),
                                         &cursor);
  if (length != sizeof(output) || cursor != sizeof(overflow) ||
      memcmp(output, overflow + 4, sizeof(output)) != 0) {
    fputs("ring buffer did not discard overwritten bytes correctly\n", stderr);
    return 1;
  }

  length = uart_console_ring_buffer_read(&ring, UINT64_MAX, output,
                                         sizeof(output), &cursor);
  if (length != 0 || cursor != sizeof(overflow)) {
    fputs("future cursor should clamp to the current buffer end\n", stderr);
    return 1;
  }
  return 0;
}