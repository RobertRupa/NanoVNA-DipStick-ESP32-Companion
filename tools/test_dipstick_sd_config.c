#include "../main/dipstick_sd_config.h"

#include <stdio.h>
#include <string.h>

static int expect(bool actual, bool expected, const char *label)
{
  if (actual == expected)
    return 0;
  fprintf(stderr, "unexpected SD config parser result for %s\n", label);
  return 1;
}

int main(void)
{
  int failures = 0;
  dipstick_sd_config_t config;
  static const uint8_t valid[] =
    "# Companion settings\r\n"
    "[wifi]\r\n"
    "ssid = Home Network\r\n"
    "password = secret-pass\r\n"
    "[serial]\r\n"
    "uart_baud=115200\r\n";
  failures += expect(dipstick_sd_config_parse(valid, sizeof(valid) - 1,
                                               &config), true, "valid file");
  failures += expect(config.have_wifi &&
                     strcmp(config.ssid, "Home Network") == 0 &&
                     strcmp(config.password, "secret-pass") == 0 &&
                     config.have_uart_baud && config.uart_baud == 115200,
                     true, "parsed Wi-Fi and UART values");

  static const uint8_t open_network[] =
    "[wifi]\nssid=Open WiFi\npassword=\n";
  failures += expect(dipstick_sd_config_parse(open_network,
                                               sizeof(open_network) - 1,
                                               &config) && config.have_wifi,
                     true, "open Wi-Fi network");

  static const uint8_t serial_only[] = "[serial]\nuart_baud=38400\n";
  failures += expect(dipstick_sd_config_parse(serial_only,
                                               sizeof(serial_only) - 1,
                                               &config) &&
                     !config.have_wifi && config.have_uart_baud &&
                     config.uart_baud == 38400, true, "serial-only file");

  static const char *const invalid_files[] = {
    "[wifi]\nssid=Home\n",
    "[wifi]\nssid=Home\npassword=short\n",
    "[wifi]\nssid=Home\npassword=secret-pass\nssid=Other\n",
    "[wifi]\nssid=Home\npassword=secret-pass\nunknown=value\n",
    "[serial]\nuart_baud=12345\n",
    "[serial]\nuart_baud=4294967296\n",
    "[other]\nkey=value\n",
    "ssid=Home\npassword=secret-pass\n",
  };
  for (size_t i = 0; i < sizeof(invalid_files) / sizeof(invalid_files[0]); i++)
    failures += expect(dipstick_sd_config_parse(
                          (const uint8_t *)invalid_files[i],
                          strlen(invalid_files[i]), &config), false,
                       "invalid file");

  static const uint8_t embedded_nul[] =
    "[wifi]\nssid=Home\npassword=secret-pass\n\0ignored";
  failures += expect(dipstick_sd_config_parse(embedded_nul,
                                               sizeof(embedded_nul) - 1,
                                               &config), false,
                     "embedded NUL");

  uint8_t too_large[DIPSTICK_SD_CONFIG_MAX_BYTES + 1] = {0};
  failures += expect(dipstick_sd_config_parse(too_large, sizeof(too_large),
                                               &config), false,
                     "oversized file");
  return failures == 0 ? 0 : 1;
}