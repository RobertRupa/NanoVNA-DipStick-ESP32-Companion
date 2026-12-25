#include "../main/serial_console_settings.h"

#include <stdio.h>

typedef struct {
  int result;
  unsigned int calls;
} persist_context_t;

static int fake_persist(void *context,
                        const serial_console_settings_t *settings)
{
  persist_context_t *persist = context;
  (void)settings;
  persist->calls++;
  return persist->result;
}

static bool same_settings(const serial_console_settings_t *left,
                          const serial_console_settings_t *right)
{
  return left->usb_enabled == right->usb_enabled &&
         left->tcp_enabled == right->tcp_enabled &&
         left->tcp_port == right->tcp_port &&
         left->tcp_auth_required == right->tcp_auth_required;
}

int main(void)
{
  int failures = 0;
  serial_console_settings_t current;
  serial_console_settings_defaults(&current);
  if (current.usb_enabled || current.tcp_enabled ||
      current.tcp_port != SERIAL_CONSOLE_DEFAULT_TCP_PORT ||
      !current.tcp_auth_required || !serial_console_settings_valid(&current)) {
    fputs("serial console defaults are incorrect\n", stderr);
    failures++;
  }

  serial_console_settings_t next = {
    .usb_enabled = true,
    .tcp_enabled = true,
    .tcp_port = SERIAL_CONSOLE_TCP_PORT_MIN,
    .tcp_auth_required = false,
  };
  if (!serial_console_settings_valid(&next)) {
    fputs("minimum TCP port should be valid\n", stderr);
    failures++;
  }
  next.tcp_port = SERIAL_CONSOLE_TCP_PORT_MAX;
  if (!serial_console_settings_valid(&next)) {
    fputs("maximum TCP port should be valid\n", stderr);
    failures++;
  }
  next.tcp_port = SERIAL_CONSOLE_TCP_PORT_MIN - 1;
  if (serial_console_settings_valid(&next)) {
    fputs("TCP port below the accepted range should be rejected\n", stderr);
    failures++;
  }
  next.tcp_port = SERIAL_CONSOLE_TCP_PORT_MAX + 1U;
  if (serial_console_settings_valid(&next)) {
    fputs("TCP port above the accepted range should be rejected\n", stderr);
    failures++;
  }

  serial_console_settings_defaults(&current);
  next.tcp_port = 2323;
  persist_context_t persist = {.result = 0};
  if (serial_console_settings_apply(&current, &next, fake_persist,
                                    &persist) != 0 ||
      !same_settings(&current, &next) || persist.calls != 1) {
    fputs("valid settings were not persisted and applied\n", stderr);
    failures++;
  }

  serial_console_settings_t before_failure = current;
  next.usb_enabled = false;
  persist.result = -7;
  if (serial_console_settings_apply(&current, &next, fake_persist,
                                    &persist) != -7 ||
      !same_settings(&current, &before_failure) || persist.calls != 2) {
    fputs("failed persistence changed the active settings\n", stderr);
    failures++;
  }

  return failures == 0 ? 0 : 1;
}