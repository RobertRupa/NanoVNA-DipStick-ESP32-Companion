#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SERIAL_CONSOLE_TCP_PORT_MIN 1024U
#define SERIAL_CONSOLE_TCP_PORT_MAX 65535U
#define SERIAL_CONSOLE_DEFAULT_TCP_PORT 2323U

typedef struct {
  bool usb_enabled;
  bool tcp_enabled;
  uint32_t tcp_port;
  bool tcp_auth_required;
} serial_console_settings_t;

typedef int (*serial_console_settings_persist_fn)(
    void *context, const serial_console_settings_t *settings);

void serial_console_settings_defaults(serial_console_settings_t *settings);
bool serial_console_settings_valid(const serial_console_settings_t *settings);
int serial_console_settings_apply(
    serial_console_settings_t *current,
    const serial_console_settings_t *next,
    serial_console_settings_persist_fn persist, void *context);