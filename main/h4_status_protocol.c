#include "h4_status_protocol.h"

#include <stdio.h>
#include <string.h>

uint8_t h4_status_rssi_percent(int8_t rssi)
{
  if (rssi >= -50)
    return 100;
  if (rssi >= -60)
    return 80;
  if (rssi >= -70)
    return 60;
  if (rssi >= -80)
    return 40;
  if (rssi >= -90)
    return 20;
  return 0;
}

bool h4_status_packet_equal(const h4_status_packet_t *left,
                            const h4_status_packet_t *right)
{
  return left != NULL && right != NULL &&
         strcmp(left->wifi_mode, right->wifi_mode) == 0 &&
         strcmp(left->wifi_ssid, right->wifi_ssid) == 0 &&
         left->wifi_rssi_percent == right->wifi_rssi_percent &&
         strcmp(left->bluetooth_status, right->bluetooth_status) == 0 &&
         strcmp(left->bluetooth_state, right->bluetooth_state) == 0 &&
         left->serial_busy == right->serial_busy &&
         strcmp(left->serial_source, right->serial_source) == 0 &&
         strcmp(left->webgui_ip, right->webgui_ip) == 0;
}

static bool safe_token(const char *text, size_t capacity)
{
  size_t length = 0;
  while (length < capacity && text[length] != '\0') {
    char ch = text[length];
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
          (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '_' ||
          ch == '.'))
      return false;
    length++;
  }
  return length > 0 && length < capacity;
}

static bool serial_source_valid(const h4_status_packet_t *packet)
{
  if (!packet->serial_busy)
    return strcmp(packet->serial_source, "none") == 0;
  return strcmp(packet->serial_source, "webgui") == 0 ||
         strcmp(packet->serial_source, "tcp") == 0 ||
         strcmp(packet->serial_source, "usb") == 0;
}

bool h4_status_format_command(const h4_status_packet_t *packet,
                              char *command, size_t command_size)
{
  if (command == NULL || command_size == 0)
    return false;
  command[0] = '\0';
  if (packet == NULL || packet->wifi_rssi_percent > 100 ||
      packet->wifi_rssi_percent % 20 != 0 ||
      !safe_token(packet->wifi_mode, sizeof(packet->wifi_mode)) ||
      !safe_token(packet->bluetooth_status,
                  sizeof(packet->bluetooth_status)) ||
      !safe_token(packet->bluetooth_state, sizeof(packet->bluetooth_state)) ||
      !safe_token(packet->serial_source, sizeof(packet->serial_source)) ||
      !serial_source_valid(packet))
    return false;

  size_t ssid_length = 0;
  while (ssid_length < sizeof(packet->wifi_ssid) &&
         packet->wifi_ssid[ssid_length] != '\0')
    ssid_length++;
  if (ssid_length == sizeof(packet->wifi_ssid))
    return false;

  char ssid_hex[H4_STATUS_SSID_MAX_LENGTH * 2 + 1];
  if (ssid_length == 0) {
    ssid_hex[0] = '-';
    ssid_hex[1] = '\0';
  } else {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < ssid_length; i++) {
      uint8_t byte = (uint8_t)packet->wifi_ssid[i];
      ssid_hex[i * 2] = hex[byte >> 4];
      ssid_hex[i * 2 + 1] = hex[byte & 0x0f];
    }
    ssid_hex[ssid_length * 2] = '\0';
  }

  const char *ip = packet->webgui_ip[0] == '\0' ? "-" : packet->webgui_ip;
  if (strcmp(ip, "-") != 0 &&
      !safe_token(ip, sizeof(packet->webgui_ip)))
    return false;

  int written = snprintf(command, command_size,
                         "dtapi status connected %s %s %u %s %s %s %s %s",
                         packet->wifi_mode, ssid_hex,
                         (unsigned)packet->wifi_rssi_percent,
                         packet->bluetooth_status, packet->bluetooth_state,
                         packet->serial_busy ? "busy" : "idle",
                         packet->serial_source, ip);
  if (written < 0 || (size_t)written >= command_size) {
    command[0] = '\0';
    return false;
  }
  return true;
}