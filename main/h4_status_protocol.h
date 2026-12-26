#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define H4_STATUS_WIFI_MODE_LENGTH 8
#define H4_STATUS_SERIAL_SOURCE_LENGTH 8
#define H4_STATUS_COMMAND_MAX_LENGTH 256
#define H4_STATUS_MIN_IDLE_PERIOD_US 15000000LL
#define H4_STATUS_REFRESH_INTERVAL_US 25000000LL

typedef struct {
  char wifi_mode[H4_STATUS_WIFI_MODE_LENGTH];
  uint8_t wifi_rssi_percent;
  bool serial_busy;
  char serial_source[H4_STATUS_SERIAL_SOURCE_LENGTH];
} h4_status_packet_t;

uint8_t h4_status_rssi_percent(int8_t rssi);
bool h4_status_idle_period_elapsed(int64_t now_us, int64_t since_us);
bool h4_status_update_due(bool has_pending_update, bool serial_busy,
                          int64_t now_us, int64_t last_activity_us,
                          int64_t last_report_us);
bool h4_status_packet_equal(const h4_status_packet_t *left,
                            const h4_status_packet_t *right);
bool h4_status_format_command(const h4_status_packet_t *packet,
                              char *command, size_t command_size);