#include "serial_console_settings.h"

#include <stddef.h>

void serial_console_settings_defaults(serial_console_settings_t *settings)
{
  if (settings == NULL)
    return;
  settings->usb_enabled = false;
  settings->tcp_enabled = false;
  settings->tcp_port = SERIAL_CONSOLE_DEFAULT_TCP_PORT;
  settings->tcp_auth_required = true;
}

bool serial_console_settings_valid(const serial_console_settings_t *settings)
{
  return settings != NULL &&
         settings->tcp_port >= SERIAL_CONSOLE_TCP_PORT_MIN &&
         settings->tcp_port <= SERIAL_CONSOLE_TCP_PORT_MAX;
}

int serial_console_settings_apply(
    serial_console_settings_t *current,
    const serial_console_settings_t *next,
    serial_console_settings_persist_fn persist, void *context)
{
  if (current == NULL || !serial_console_settings_valid(next) ||
      persist == NULL)
    return -1;

  int result = persist(context, next);
  if (result != 0)
    return result;

  *current = *next;
  return 0;
}