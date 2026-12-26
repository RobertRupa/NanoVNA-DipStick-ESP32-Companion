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

static bool period_elapsed(int64_t now_us, int64_t since_us,
                           int64_t period_us)
{
  return now_us >= since_us &&
         now_us - since_us >= period_us;
}

bool h4_status_idle_period_elapsed(int64_t now_us, int64_t since_us)
{
  return period_elapsed(now_us, since_us, H4_STATUS_MIN_IDLE_PERIOD_US);
}

bool h4_status_update_due(bool has_pending_update, bool serial_busy,
                          int64_t now_us, int64_t last_activity_us,
                          int64_t last_report_us)
{
  bool refresh_due = period_elapsed(now_us, last_report_us,
                                    H4_STATUS_REFRESH_INTERVAL_US);
  return (has_pending_update || refresh_due) && !serial_busy &&
         h4_status_idle_period_elapsed(now_us, last_activity_us) &&
         h4_status_idle_period_elapsed(now_us, last_report_us);
}

bool h4_status_packet_equal(const h4_status_packet_t *left,
                            const h4_status_packet_t *right)
{
  return left != NULL && right != NULL &&
         strcmp(left->wifi_mode, right->wifi_mode) == 0 &&
         left->wifi_rssi_percent == right->wifi_rssi_percent &&
         left->serial_busy == right->serial_busy &&
         strcmp(left->serial_source, right->serial_source) == 0;
}

static bool field_equals(const char *field, size_t capacity,
                         const char *value)
{
  return memchr(field, '\0', capacity) != NULL && strcmp(field, value) == 0;
}

static bool wifi_mode_valid(const char *mode)
{
  return field_equals(mode, H4_STATUS_WIFI_MODE_LENGTH, "OFF") ||
         field_equals(mode, H4_STATUS_WIFI_MODE_LENGTH, "STA") ||
         field_equals(mode, H4_STATUS_WIFI_MODE_LENGTH, "AP") ||
         field_equals(mode, H4_STATUS_WIFI_MODE_LENGTH, "AP+STA") ||
         field_equals(mode, H4_STATUS_WIFI_MODE_LENGTH, "unknown");
}

static bool serial_source_valid(const h4_status_packet_t *packet)
{
  if (!packet->serial_busy)
    return field_equals(packet->serial_source,
                        H4_STATUS_SERIAL_SOURCE_LENGTH, "none");
  return field_equals(packet->serial_source,
                      H4_STATUS_SERIAL_SOURCE_LENGTH, "webgui") ||
         field_equals(packet->serial_source,
                      H4_STATUS_SERIAL_SOURCE_LENGTH, "tcp") ||
         field_equals(packet->serial_source,
                      H4_STATUS_SERIAL_SOURCE_LENGTH, "usb");
}

bool h4_status_format_command(const h4_status_packet_t *packet,
                              char *command, size_t command_size)
{
  if (command == NULL || command_size == 0)
    return false;
  command[0] = '\0';
  if (packet == NULL || packet->wifi_rssi_percent > 100 ||
      packet->wifi_rssi_percent % 20 != 0 ||
      !wifi_mode_valid(packet->wifi_mode) ||
      !serial_source_valid(packet))
    return false;

  int written = snprintf(command, command_size,
                         "dtapi status %s %u %s %s",
                         packet->wifi_mode,
                         (unsigned)packet->wifi_rssi_percent,
                         packet->serial_busy ? "busy" : "idle",
                         packet->serial_source);
  if (written < 0 || (size_t)written >= command_size) {
    command[0] = '\0';
    return false;
  }
  return true;
}