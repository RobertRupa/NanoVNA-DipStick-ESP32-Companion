#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define H4_STATUS_SSID_MAX_LENGTH 32
#define H4_STATUS_WIFI_MODE_LENGTH 8
#define H4_STATUS_BT_STATUS_LENGTH 16
#define H4_STATUS_BT_STATE_LENGTH 16
#define H4_STATUS_SERIAL_SOURCE_LENGTH 8
#define H4_STATUS_IP_LENGTH 16
#define H4_STATUS_COMMAND_MAX_LENGTH 256

typedef struct {
  char wifi_mode[H4_STATUS_WIFI_MODE_LENGTH];
  char wifi_ssid[H4_STATUS_SSID_MAX_LENGTH + 1];
  uint8_t wifi_rssi_percent;
  char bluetooth_status[H4_STATUS_BT_STATUS_LENGTH];
  char bluetooth_state[H4_STATUS_BT_STATE_LENGTH];
  bool serial_busy;
  char serial_source[H4_STATUS_SERIAL_SOURCE_LENGTH];
  char webgui_ip[H4_STATUS_IP_LENGTH];
} h4_status_packet_t;

uint8_t h4_status_rssi_percent(int8_t rssi);
bool h4_status_packet_equal(const h4_status_packet_t *left,
                            const h4_status_packet_t *right);
bool h4_status_format_command(const h4_status_packet_t *packet,
                              char *command, size_t command_size);