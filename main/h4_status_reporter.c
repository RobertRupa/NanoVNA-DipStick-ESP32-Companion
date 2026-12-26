#include "h4_status_reporter.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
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
  int64_t occurred_us;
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
  packet->wifi_rssi_percent = wifi_status.station_connected
                                  ? h4_status_rssi_percent(wifi_status.rssi)
                                  : 0;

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
  (void)busy;
  (void)source;
  QueueHandle_t queue = context;
  if (queue == NULL)
    return;
  h4_status_activity_t activity = {.occurred_us = esp_timer_get_time()};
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
  int64_t last_activity_us = esp_timer_get_time();
  int64_t last_report_us = last_activity_us;
  int64_t retry_after_us = 0;

  for (;;) {
    h4_status_activity_t activity;
    if (xQueueReceive(activity_queue, &activity,
                      pdMS_TO_TICKS(H4_STATUS_POLL_INTERVAL_MS)) == pdTRUE &&
        activity.occurred_us > last_activity_us)
      last_activity_us = activity.occurred_us;
    while (xQueueReceive(activity_queue, &activity, 0) == pdTRUE)
      if (activity.occurred_us > last_activity_us)
        last_activity_us = activity.occurred_us;

    h4_status_packet_t current;
    collect_status(&current);
    bool has_pending_update = !have_previous ||
                              !h4_status_packet_equal(&previous, &current);
    int64_t now_us = esp_timer_get_time();
    if (retry_after_us > now_us ||
        !h4_status_update_due(has_pending_update, current.serial_busy,
                              now_us, last_activity_us, last_report_us))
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
      last_report_us = esp_timer_get_time();
      retry_after_us = 0;
    } else {
      ESP_LOGD(TAG, "Status packet send failed: %s", esp_err_to_name(err));
      retry_after_us = esp_timer_get_time() +
                       (int64_t)H4_STATUS_RETRY_DELAY_MS * 1000;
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