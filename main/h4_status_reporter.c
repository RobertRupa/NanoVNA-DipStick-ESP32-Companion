#include "h4_status_reporter.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "h4_status_protocol.h"
#include "uart_bridge.h"
#include "wifi_manager.h"

#define H4_STATUS_TASK_STACK_SIZE 4096
#define H4_STATUS_POLL_INTERVAL_MS 1000
#define H4_STATUS_RETRY_DELAY_MS 5000
#define H4_STATUS_COMMAND_TIMEOUT_MS 3000
#define H4_STATUS_ACTIVITY_QUEUE_LENGTH 16

typedef struct {
  bool busy;
  uart_bridge_source_t source;
} h4_status_activity_t;

static const char *TAG = "h4_status";
static TaskHandle_t status_task;
static QueueHandle_t activity_queue;

static const char *serial_source_name(uart_bridge_source_t source)
{
  switch (source) {
    case UART_BRIDGE_SOURCE_HTTP: return "webgui";
    case UART_BRIDGE_SOURCE_USB: return "usb";
    case UART_BRIDGE_SOURCE_TCP: return "tcp";
    case UART_BRIDGE_SOURCE_STATUS: return "none";
    default: return "unknown";
  }
}

static void collect_status(h4_status_packet_t *packet)
{
  memset(packet, 0, sizeof(*packet));
  wifi_manager_status_t wifi_status;
  wifi_manager_get_status(&wifi_status);
  strlcpy(packet->wifi_mode, wifi_status.mode, sizeof(packet->wifi_mode));
  strlcpy(packet->wifi_ssid, wifi_status.connected_ssid,
          sizeof(packet->wifi_ssid));
  packet->wifi_rssi_percent = wifi_status.station_connected
                                  ? h4_status_rssi_percent(wifi_status.rssi)
                                  : 0;
  strlcpy(packet->bluetooth_status, "disabled",
          sizeof(packet->bluetooth_status));
  strlcpy(packet->bluetooth_state, "not_initialized",
          sizeof(packet->bluetooth_state));
  strlcpy(packet->webgui_ip, wifi_status.webgui_ip,
          sizeof(packet->webgui_ip));

  bool busy = false;
  uart_bridge_source_t source = UART_BRIDGE_SOURCE_HTTP;
  uart_bridge_get_activity(&busy, &source);
  packet->serial_busy = busy;
  strlcpy(packet->serial_source,
          busy ? serial_source_name(source) : "none",
          sizeof(packet->serial_source));
}

static void activity_changed(void *context, bool busy,
                             uart_bridge_source_t source)
{
  QueueHandle_t queue = context;
  if (queue == NULL)
    return;
  h4_status_activity_t activity = {.busy = busy, .source = source};
  if (xQueueSend(queue, &activity, 0) != pdTRUE) {
    xQueueReset(queue);
    xQueueSend(queue, &activity, 0);
  }
}

static void h4_status_task(void *context)
{
  (void)context;
  h4_status_packet_t previous = {0};
  bool have_previous = false;

  for (;;) {
    h4_status_activity_t activity;
    bool has_activity = xQueueReceive(
        activity_queue, &activity,
        pdMS_TO_TICKS(have_previous ? H4_STATUS_POLL_INTERVAL_MS : 0)) ==
        pdTRUE;

    h4_status_packet_t current;
    collect_status(&current);
    if (has_activity) {
      current.serial_busy = activity.busy;
      strlcpy(current.serial_source,
              activity.busy ? serial_source_name(activity.source) : "none",
              sizeof(current.serial_source));
    }
    if (have_previous && h4_status_packet_equal(&previous, &current))
      continue;

    char command[H4_STATUS_COMMAND_MAX_LENGTH];
    if (!h4_status_format_command(&current, command, sizeof(command))) {
      ESP_LOGE(TAG, "Could not encode status packet");
      vTaskDelay(pdMS_TO_TICKS(H4_STATUS_RETRY_DELAY_MS));
      continue;
    }

    esp_err_t err = uart_bridge_status_command(command,
                                               H4_STATUS_COMMAND_TIMEOUT_MS);
    if (err == ESP_OK) {
      previous = current;
      have_previous = true;
    } else {
      ESP_LOGD(TAG, "Status packet send failed: %s", esp_err_to_name(err));
      vTaskDelay(pdMS_TO_TICKS(H4_STATUS_RETRY_DELAY_MS));
      ulTaskNotifyTake(pdTRUE, 0);
    }
  }
}

esp_err_t h4_status_reporter_start(void)
{
  if (status_task != NULL)
    return ESP_OK;

  activity_queue = xQueueCreate(H4_STATUS_ACTIVITY_QUEUE_LENGTH,
                                sizeof(h4_status_activity_t));
  if (activity_queue == NULL)
    return ESP_ERR_NO_MEM;

  if (xTaskCreate(h4_status_task, "h4_status", H4_STATUS_TASK_STACK_SIZE,
                  NULL, tskIDLE_PRIORITY + 1, &status_task) != pdPASS) {
    vQueueDelete(activity_queue);
    activity_queue = NULL;
    return ESP_ERR_NO_MEM;
  }
  uart_bridge_set_activity_callback(activity_changed, activity_queue);
  return ESP_OK;
}