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

int main(void)
{
  int failures = check_rssi();
  h4_status_packet_t packet = {
    .wifi_mode = "AP+STA",
    .wifi_ssid = "Field Test",
    .wifi_rssi_percent = 80,
    .bluetooth_status = "disabled",
    .bluetooth_state = "not_initialized",
    .serial_busy = true,
    .serial_source = "webgui",
    .webgui_ip = "192.168.4.1",
  };
  char command[H4_STATUS_COMMAND_MAX_LENGTH];
  static const char expected[] =
      "dtapi status connected AP+STA 4669656c642054657374 80 disabled "
      "not_initialized busy webgui 192.168.4.1";
  if (!h4_status_format_command(&packet, command, sizeof(command)) ||
      strcmp(command, expected) != 0 || strchr(command, '\n') != NULL ||
      strchr(command, '\r') != NULL) {
    fputs("status command is not one correctly encoded line\n", stderr);
    failures++;
  }

  packet.wifi_ssid[0] = '\0';
  packet.wifi_rssi_percent = 0;
  packet.serial_busy = false;
  packet.serial_source[0] = 'n';
  packet.serial_source[1] = 'o';
  packet.serial_source[2] = 'n';
  packet.serial_source[3] = 'e';
  packet.serial_source[4] = '\0';
  packet.webgui_ip[0] = '\0';
  static const char empty_expected[] =
      "dtapi status connected AP+STA - 0 disabled not_initialized idle none -";
  if (!h4_status_format_command(&packet, command, sizeof(command)) ||
      strcmp(command, empty_expected) != 0) {
    fputs("empty status fields were not represented safely\n", stderr);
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