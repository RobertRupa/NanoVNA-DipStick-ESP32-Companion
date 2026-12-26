#include "../main/h4_status_protocol.h"

#include <stdio.h>
#include <string.h>

static int check_rssi(void)
{
  static const struct {
    int8_t rssi;
    uint8_t expected;
  } cases[] = {
    {-100, 0}, {-91, 0}, {-90, 20}, {-81, 20}, {-80, 40},
    {-71, 40}, {-70, 60}, {-61, 60}, {-60, 80}, {-51, 80},
    {-50, 100}, {-20, 100},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    if (h4_status_rssi_percent(cases[i].rssi) != cases[i].expected) {
      fputs("RSSI bucket boundary is incorrect\n", stderr);
      return 1;
    }
  }
  return 0;
}

static int check_update_quiet_period(void)
{
  const int64_t quiet_period_us = 15000000;
  const int64_t refresh_interval_us = 25000000;
  if (h4_status_update_due(true, false, quiet_period_us - 1, 0, 0)) {
    fputs("status update was sent before the 15-second quiet period\n", stderr);
    return 1;
  }
  if (!h4_status_update_due(true, false, quiet_period_us,
                            0, 0)) {
    fputs("status update was not allowed after 15 seconds of quiet\n", stderr);
    return 1;
  }
  if (h4_status_update_due(true, true, quiet_period_us * 2, 0, 0)) {
    fputs("status update was allowed while the UART was busy\n", stderr);
    return 1;
  }
  if (h4_status_update_due(true, false, quiet_period_us * 2,
                           quiet_period_us + 1, 0)) {
    fputs("recent UART activity did not restart the quiet period\n", stderr);
    return 1;
  }
  if (h4_status_update_due(true, false, quiet_period_us * 2,
                           0, quiet_period_us + 1)) {
    fputs("recent status report did not restart the quiet period\n", stderr);
    return 1;
  }
  if (h4_status_update_due(false, false, refresh_interval_us - 1, 0, 0)) {
    fputs("unchanged status was refreshed before 25 seconds\n", stderr);
    return 1;
  }
  if (!h4_status_update_due(false, false, refresh_interval_us, 0, 0)) {
    fputs("unchanged status was not refreshed after 25 seconds\n", stderr);
    return 1;
  }
  if (h4_status_update_due(false, false, refresh_interval_us * 2 - 1,
                           0, refresh_interval_us)) {
    fputs("status was refreshed before 25 seconds from the previous report\n",
          stderr);
    return 1;
  }
  if (!h4_status_update_due(false, false, refresh_interval_us * 2,
                            0, refresh_interval_us)) {
    fputs("status was not refreshed 25 seconds after the previous report\n",
          stderr);
    return 1;
  }
  if (h4_status_update_due(false, false, refresh_interval_us,
                           refresh_interval_us - 1, 0)) {
    fputs("status refresh ignored recent UART activity\n", stderr);
    return 1;
  }
  if (h4_status_update_due(false, true, refresh_interval_us, 0, 0)) {
    fputs("status refresh was allowed while the UART was busy\n", stderr);
    return 1;
  }
  return 0;
}

int main(void)
{
  int failures = check_rssi() + check_update_quiet_period();
  h4_status_packet_t packet = {
    .wifi_mode = "AP+STA",
    .wifi_rssi_percent = 80,
    .serial_busy = true,
    .serial_source = "webgui",
  };
  char command[H4_STATUS_COMMAND_MAX_LENGTH];
  static const char expected[] =
      "dtapi status AP+STA 80 busy webgui";
  if (!h4_status_format_command(&packet, command, sizeof(command)) ||
      strcmp(command, expected) != 0 || strchr(command, '\n') != NULL ||
      strchr(command, '\r') != NULL) {
    fputs("status command is not one correctly encoded line\n", stderr);
    failures++;
  }
  static const char *const valid_modes[] = {
    "OFF", "STA", "AP", "AP+STA", "unknown",
  };
  for (size_t i = 0; i < sizeof(valid_modes) / sizeof(valid_modes[0]); i++) {
    strcpy(packet.wifi_mode, valid_modes[i]);
    if (!h4_status_format_command(&packet, command, sizeof(command))) {
      fputs("documented Wi-Fi mode was rejected\n", stderr);
      failures++;
    }
  }
  strcpy(packet.wifi_mode, "AP+STA");

  packet.wifi_rssi_percent = 0;
  packet.serial_busy = false;
  strcpy(packet.serial_source, "none");
  static const char idle_expected[] =
      "dtapi status AP+STA 0 idle none";
  if (!h4_status_format_command(&packet, command, sizeof(command)) ||
      strcmp(command, idle_expected) != 0) {
    fputs("idle status was formatted incorrectly\n", stderr);
    failures++;
  }

  h4_status_packet_t copy = packet;
  if (!h4_status_packet_equal(&packet, &copy)) {
    fputs("identical status snapshots compare unequal\n", stderr);
    failures++;
  }
  copy.wifi_rssi_percent = 20;
  if (h4_status_packet_equal(&packet, &copy)) {
    fputs("changed status snapshots compare equal\n", stderr);
    failures++;
  }

  packet.serial_busy = false;
  strcpy(packet.serial_source, "webgui");
  if (h4_status_format_command(&packet, command, sizeof(command))) {
    fputs("idle serial status accepted a busy source\n", stderr);
    failures++;
  }
  strcpy(packet.serial_source, "none");
  strcpy(packet.wifi_mode, "AP STA");
  if (h4_status_format_command(&packet, command, sizeof(command))) {
    fputs("unsafe status token was accepted\n", stderr);
    failures++;
  }
  strcpy(packet.wifi_mode, "ADHOC");
  if (h4_status_format_command(&packet, command, sizeof(command))) {
    fputs("unsupported Wi-Fi mode was accepted\n", stderr);
    failures++;
  }
  strcpy(packet.wifi_mode, "AP+STA");
  if (h4_status_format_command(&packet, command, 8)) {
    fputs("undersized status buffer was accepted\n", stderr);
    failures++;
  }

  packet.wifi_rssi_percent = 42;
  if (h4_status_format_command(&packet, command, sizeof(command))) {
    fputs("non-20-percent RSSI bucket was accepted\n", stderr);
    failures++;
  }
  return failures == 0 ? 0 : 1;
}