#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SERIAL_CONSOLE_PROTOCOL_LINE_SIZE 64U
#define SERIAL_CONSOLE_WRITE_CHUNK_SIZE 64U

typedef struct {
  char line[SERIAL_CONSOLE_PROTOCOL_LINE_SIZE];
  size_t length;
  bool invalid;
} serial_console_line_state_t;

typedef bool (*serial_console_line_callback_t)(void *context,
                                               const char *line,
                                               bool invalid);
typedef bool (*serial_console_write_callback_t)(void *context,
                                                const char *data,
                                                size_t length);

void serial_console_line_reset(serial_console_line_state_t *state);
bool serial_console_line_feed(serial_console_line_state_t *state,
                              const uint8_t *data, size_t length,
                              serial_console_line_callback_t callback,
                              void *context);
bool serial_console_write_chunked(const char *data, size_t length,
                                  serial_console_write_callback_t callback,
                                  void *context);
bool serial_console_parse_auth_line(const char *line, const char **token);