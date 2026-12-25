#pragma once

#include <stdbool.h>
#include <stdint.h>

bool dipstick_command_is_allowed(const char *command);
uint32_t dipstick_command_timeout_ms(const char *command,
                                     uint32_t configured_timeout_ms);
