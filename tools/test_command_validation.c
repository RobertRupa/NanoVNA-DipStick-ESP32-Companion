#include "../main/command_validation.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int expect_allowed(const char *command, bool expected)
{
  bool actual = dipstick_command_is_allowed(command);
  if (actual == expected)
    return 0;
  fprintf(stderr, "unexpected validation result for: %s\n", command);
  return 1;
}

int main(void)
{
  int failures = 0;
  failures += expect_allowed("dtapi config", true);
  failures += expect_allowed("dtapi config set theme 1", true);
  failures += expect_allowed("dtapi config set serial_speed 115200", true);
  failures += expect_allowed("dtapi chart swr 50000 3000000000 201", true);
  failures += expect_allowed("dtapi chart smith 14000000 14350000 101", true);
  failures += expect_allowed("dtapi chart unknown 14000000 14350000 101", false);
  failures += expect_allowed("dtapi chart swr 50000 50000 101", false);
  failures += expect_allowed("dtapi chart swr 50000 60000 202", false);
  failures += expect_allowed("dtapi filter 50000 60000 2", true);
  failures += expect_allowed("dtapi filter 50000 60000 1", false);
  failures += expect_allowed("dtapi choke", true);
  failures += expect_allowed("dtapi choke now", false);
  failures += expect_allowed("dtapi sd list", false);
  failures += expect_allowed("dtapi sd info", false);
  failures += expect_allowed("dtapi stm32", false);
  failures += expect_allowed("dtapi stm32 extra", false);
  failures += expect_allowed("dtapi sd info extra", false);
  failures += expect_allowed("dtapi sd read ESP32.INI", false);
  failures += expect_allowed("dtapi sd page @ 0", false);
  failures += expect_allowed("dtapi sd range DIR/file.bin 0 512", false);
  failures += expect_allowed("dtapi sd upload", false);
  failures += expect_allowed("dtapi sd upload BEGIN", false);
  failures += expect_allowed("dtapi sd read .", false);
  failures += expect_allowed("dtapi sd write ESP32.INI", false);
  failures += expect_allowed("chart swr 50000 60000 2", false);
  failures += expect_allowed("filter 50000 60000 2", false);
  failures += expect_allowed("choke", false);
  failures += expect_allowed("dtapi config set admin 1", false);
  failures += expect_allowed("dtapi config set theme 4294967296", false);
  failures += expect_allowed("dtapi chart swr 50000 60000 2; reboot", false);
  if (dipstick_command_timeout_ms("dtapi chart swr 50000 60000 2", 5000) != 180000 ||
      dipstick_command_timeout_ms("dtapi choke", 5000) != 180000 ||
      dipstick_command_timeout_ms("dtapi filter 50000 60000 2", 5000) != 180000 ||
      dipstick_command_timeout_ms("dtapi sd list", 5000) != 5000 ||
      dipstick_command_timeout_ms("dtapi config", 5000) != 5000 ||
      dipstick_command_timeout_ms("version", 10000) != 5000) {
    fputs("command-specific timeout policy is incorrect\n", stderr);
    failures++;
  }
  return failures == 0 ? 0 : 1;
}