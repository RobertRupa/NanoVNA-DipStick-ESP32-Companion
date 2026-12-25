#include "serial_console_protocol.h"

#include <string.h>

void serial_console_line_reset(serial_console_line_state_t *state)
{
  if (state == NULL)
    return;
  state->length = 0;
  state->invalid = false;
}

bool serial_console_line_feed(serial_console_line_state_t *state,
                              const uint8_t *data, size_t length,
                              serial_console_line_callback_t callback,
                              void *context)
{
  if (state == NULL || (data == NULL && length != 0) || callback == NULL)
    return false;

  for (size_t i = 0; i < length; i++) {
    uint8_t ch = data[i];
    if (ch == '\r' || ch == '\n') {
      if (state->length != 0 || state->invalid) {
        state->line[state->length] = '\0';
        if (!callback(context, state->line, state->invalid))
          return false;
      }
      serial_console_line_reset(state);
      continue;
    }
    if (state->invalid)
      continue;
    if (ch < 0x20 || ch > 0x7e ||
        state->length + 1 >= sizeof(state->line)) {
      state->invalid = true;
      continue;
    }
    state->line[state->length++] = (char)ch;
  }
  return true;
}

bool serial_console_write_chunked(const char *data, size_t length,
                                  serial_console_write_callback_t callback,
                                  void *context)
{
  if ((data == NULL && length != 0) || callback == NULL)
    return false;

  size_t offset = 0;
  while (offset < length) {
    size_t chunk = length - offset;
    if (chunk > SERIAL_CONSOLE_WRITE_CHUNK_SIZE)
      chunk = SERIAL_CONSOLE_WRITE_CHUNK_SIZE;
    if (!callback(context, data + offset, chunk))
      return false;
    offset += chunk;
  }
  return true;
}

bool serial_console_parse_auth_line(const char *line, const char **token)
{
  static const char prefix[] = "AUTH ";
  if (line == NULL || token == NULL ||
      strncmp(line, prefix, sizeof(prefix) - 1) != 0)
    return false;
  const char *value = line + sizeof(prefix) - 1;
  if (strlen(value) != 32)
    return false;
  *token = value;
  return true;
}