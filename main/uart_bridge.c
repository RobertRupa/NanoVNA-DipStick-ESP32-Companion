#include "uart_bridge.h"

#include <stdbool.h>
#include <string.h>

#include "command_validation.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "h4_status_protocol.h"
#include "uart_response_terminator.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "soc/soc_caps.h"

#define VNA_UART_PORT UART_NUM_1
#define UART_RX_BUFFER_SIZE 4096
#define UART_TX_BUFFER_SIZE 1024
#define UART_SETTINGS_NAMESPACE "uart_bridge"
#define UART_SETTINGS_BAUD_KEY "baud"

static const char *TAG = "uart_bridge";
static uint32_t configured_baud;

typedef struct {
  const char *command;
  char *response;
  size_t response_size;
  uint32_t timeout_ms;
  uart_bridge_source_t source;
  esp_err_t result;
  SemaphoreHandle_t completed;
} uart_command_request_t;

static QueueHandle_t command_queue;
static SemaphoreHandle_t uart_access_lock;
static portMUX_TYPE bridge_state_lock = portMUX_INITIALIZER_UNLOCKED;
static bool raw_session_pending;
static TaskHandle_t raw_session_owner;
static uart_console_ring_buffer_t console_buffer;
static portMUX_TYPE console_buffer_lock = portMUX_INITIALIZER_UNLOCKED;
static bool serial_busy;
static uart_bridge_source_t serial_source;
static int64_t last_non_status_activity_us;
static uart_bridge_activity_callback_t activity_callback;
static void *activity_callback_context;

static bool bootloader_is_pending(void)
{
  portENTER_CRITICAL(&bridge_state_lock);
  bool pending = raw_session_pending;
  portEXIT_CRITICAL(&bridge_state_lock);
  return pending;
}

static void set_serial_activity(bool busy, uart_bridge_source_t source)
{
  uart_bridge_activity_callback_t callback = NULL;
  void *context = NULL;
  bool changed;
  portENTER_CRITICAL(&bridge_state_lock);
  changed = serial_busy != busy || (busy && serial_source != source);
  serial_busy = busy;
  serial_source = busy ? source : UART_BRIDGE_SOURCE_HTTP;
  if (source != UART_BRIDGE_SOURCE_STATUS)
    last_non_status_activity_us = esp_timer_get_time();
  if (changed) {
    callback = activity_callback;
    context = activity_callback_context;
  }
  portEXIT_CRITICAL(&bridge_state_lock);
  if (callback != NULL)
    callback(context, busy, source);
}

static bool status_quiet_period_elapsed(void)
{
  int64_t now_us = esp_timer_get_time();
  portENTER_CRITICAL(&bridge_state_lock);
  int64_t last_activity_us = last_non_status_activity_us;
  bool busy = serial_busy;
  portEXIT_CRITICAL(&bridge_state_lock);
  return !busy &&
         h4_status_idle_period_elapsed(now_us, last_activity_us);
}

static void console_buffer_append(const uint8_t *data, size_t length)
{
  portENTER_CRITICAL(&console_buffer_lock);
  uart_console_ring_buffer_append(&console_buffer, data, length);
  portEXIT_CRITICAL(&console_buffer_lock);
}

bool uart_bridge_baud_supported(uint32_t baud)
{
  static const uint32_t rates[] = {
      300,    600,     1200,    2400,    4800,    9600,
      14400,  19200,   28800,   38400,   57600,   76800,
      115200, 230400,  460800,  500000,  576000,  921600,
      1000000, 1152000, 1500000, 2000000, 2500000, 3000000};
  for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
    if (rates[i] == baud)
      return true;
  return false;
}

static uint32_t load_uart_baud(void)
{
  nvs_handle_t nvs;
  uint32_t baud = CONFIG_DIPSTICK_UART_BAUD;
  if (nvs_open(UART_SETTINGS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK)
    return baud;
  uint32_t stored_baud;
  if (nvs_get_u32(nvs, UART_SETTINGS_BAUD_KEY, &stored_baud) == ESP_OK &&
      uart_bridge_baud_supported(stored_baud))
    baud = stored_baud;
  nvs_close(nvs);
  return baud;
}

static esp_err_t apply_uart_baud(uint32_t baud)
{
  esp_err_t err = uart_set_parity(VNA_UART_PORT, UART_PARITY_DISABLE);
  if (err == ESP_OK)
    err = uart_set_baudrate(VNA_UART_PORT, baud);
  if (err == ESP_OK) {
    uart_flush_input(VNA_UART_PORT);
    configured_baud = baud;
  }
  return err;
}

static esp_err_t uart_bridge_execute(const char *command, char *response,
                                     size_t response_size,
                                     uint32_t timeout_ms)
{
  response[0] = '\0';
  uart_flush_input(VNA_UART_PORT);
  size_t command_length = strlen(command);
  int written = uart_write_bytes(VNA_UART_PORT, command, command_length);
  if (written != (int)command_length)
    return ESP_FAIL;
  const char carriage_return = '\r';
  if (uart_write_bytes(VNA_UART_PORT, &carriage_return, 1) != 1)
    return ESP_FAIL;

  uart_response_terminator_t terminator;
  uart_response_terminator_init(&terminator);
  bool detect_dtapi_end = strncmp(command, "dtapi ", 6) == 0;
  size_t response_length = 0;
  bool overflow = false;
  int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
  uint8_t input[128];

  while (esp_timer_get_time() < deadline) {
    int received = uart_read_bytes(VNA_UART_PORT, input, sizeof(input),
                                   pdMS_TO_TICKS(100));
    if (received > 0)
      console_buffer_append(input, (size_t)received);
    for (int i = 0; i < received; i++) {
      char ch = (char)input[i];
      if (response_length + 1 < response_size)
        response[response_length++] = ch;
      else
        overflow = true;

      uart_response_terminator_result_t terminator_result =
          uart_response_terminator_feed(&terminator, (uint8_t)ch,
                                        detect_dtapi_end);
      if (terminator_result != UART_RESPONSE_INCOMPLETE) {
        if (!overflow && terminator_result == UART_RESPONSE_PROMPT)
          response_length -= sizeof("ch> ") - 1;
        response[response_length] = '\0';
        return overflow ? ESP_ERR_INVALID_SIZE : ESP_OK;
      }
    }
  }

  if (response_length < response_size)
    response[response_length] = '\0';
  return ESP_ERR_TIMEOUT;
}


static void uart_worker_task(void *context)
{
  (void)context;
  uart_command_request_t *request;
  while (xQueueReceive(command_queue, &request, portMAX_DELAY) == pdTRUE) {
    if (xSemaphoreTake(uart_access_lock, 0) != pdTRUE) {
      request->result = ESP_ERR_INVALID_STATE;
    } else {
      if (bootloader_is_pending())
        request->result = ESP_ERR_INVALID_STATE;
      else if (request->source == UART_BRIDGE_SOURCE_STATUS &&
               !status_quiet_period_elapsed())
        request->result = ESP_ERR_INVALID_STATE;
      else {
        bool track_activity = request->source != UART_BRIDGE_SOURCE_STATUS;
        if (track_activity)
          set_serial_activity(true, request->source);
        request->result = uart_bridge_execute(request->command,
                                              request->response,
                                              request->response_size,
                                              request->timeout_ms);
        if (track_activity)
          set_serial_activity(false, UART_BRIDGE_SOURCE_HTTP);
      }
      xSemaphoreGive(uart_access_lock);
    }
    xSemaphoreGive(request->completed);
  }
}

esp_err_t uart_bridge_init(void)
{
  configured_baud = load_uart_baud();
  const uart_config_t config = {
    .baud_rate = configured_baud,
    .data_bits = UART_DATA_8_BITS,
    .parity = UART_PARITY_DISABLE,
    .stop_bits = UART_STOP_BITS_1,
    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
    .source_clk = UART_SCLK_DEFAULT,
  };
  esp_err_t err = uart_driver_install(VNA_UART_PORT, UART_RX_BUFFER_SIZE,
                                      UART_TX_BUFFER_SIZE, 0, NULL, 0);
  if (err != ESP_OK)
    return err;
  err = uart_param_config(VNA_UART_PORT, &config);
  if (err != ESP_OK)
    return err;
  err = uart_set_pin(VNA_UART_PORT, CONFIG_DIPSTICK_UART_TX_GPIO,
                     CONFIG_DIPSTICK_UART_RX_GPIO, UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE);
  if (err != ESP_OK)
    return err;

  uart_access_lock = xSemaphoreCreateMutex();
  if (uart_access_lock == NULL)
    return ESP_ERR_NO_MEM;
  command_queue = xQueueCreate(4, sizeof(uart_command_request_t *));
  if (command_queue == NULL) {
    vSemaphoreDelete(uart_access_lock);
    uart_access_lock = NULL;
    return ESP_ERR_NO_MEM;
  }

  portENTER_CRITICAL(&bridge_state_lock);
  last_non_status_activity_us = esp_timer_get_time();
  portEXIT_CRITICAL(&bridge_state_lock);

  BaseType_t core_id = SOC_CPU_CORES_NUM > 1 ? 1 : 0;
  if (xTaskCreatePinnedToCore(uart_worker_task, "stm32_uart", 4096, NULL, 5,
                              NULL, core_id) != pdPASS) {
    vQueueDelete(command_queue);
    command_queue = NULL;
    vSemaphoreDelete(uart_access_lock);
    uart_access_lock = NULL;
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "UART worker started on CPU core %d", (int)core_id);
  return ESP_OK;
}

uint32_t uart_bridge_baud(void)
{
  return configured_baud;
}

static esp_err_t set_uart_baud(uint32_t baud, bool persist)
{
  if (!uart_bridge_baud_supported(baud))
    return ESP_ERR_INVALID_ARG;
  if (uart_access_lock == NULL ||
      xSemaphoreTake(uart_access_lock, 0) != pdTRUE)
    return ESP_ERR_INVALID_STATE;
  if (bootloader_is_pending()) {
    xSemaphoreGive(uart_access_lock);
    return ESP_ERR_INVALID_STATE;
  }
  uint32_t previous_baud = configured_baud;
  esp_err_t err = apply_uart_baud(baud);
  if (err == ESP_OK && persist) {
    nvs_handle_t nvs;
    err = nvs_open(UART_SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
      err = nvs_set_u32(nvs, UART_SETTINGS_BAUD_KEY, baud);
      if (err == ESP_OK)
        err = nvs_commit(nvs);
      nvs_close(nvs);
    }
    if (err != ESP_OK)
      apply_uart_baud(previous_baud);
  }
  portENTER_CRITICAL(&bridge_state_lock);
  last_non_status_activity_us = esp_timer_get_time();
  portEXIT_CRITICAL(&bridge_state_lock);
  xSemaphoreGive(uart_access_lock);
  return err;
}

esp_err_t uart_bridge_set_baud(uint32_t baud)
{
  return set_uart_baud(baud, false);
}

esp_err_t uart_bridge_set_baud_persistent(uint32_t baud)
{
  return set_uart_baud(baud, true);
}

esp_err_t uart_bridge_raw_session_acquire(void)
{
  if (uart_access_lock == NULL)
    return ESP_ERR_INVALID_STATE;
  portENTER_CRITICAL(&bridge_state_lock);
  if (raw_session_pending) {
    portEXIT_CRITICAL(&bridge_state_lock);
    return ESP_ERR_INVALID_STATE;
  }
  raw_session_pending = true;
  portEXIT_CRITICAL(&bridge_state_lock);

  xSemaphoreTake(uart_access_lock, portMAX_DELAY);
  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  portENTER_CRITICAL(&bridge_state_lock);
  raw_session_owner = current_task;
  portEXIT_CRITICAL(&bridge_state_lock);
  set_serial_activity(true, UART_BRIDGE_SOURCE_HTTP);
  uart_flush_input(VNA_UART_PORT);

  return ESP_OK;
}

esp_err_t uart_bridge_bootloader_acquire(void)
{
  return uart_bridge_raw_session_acquire();
}

esp_err_t uart_bridge_bootloader_begin(void)
{
  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  portENTER_CRITICAL(&bridge_state_lock);
  bool owns_uart = raw_session_owner == current_task;
  portEXIT_CRITICAL(&bridge_state_lock);
  if (!owns_uart)
    return ESP_ERR_INVALID_STATE;

  uart_flush_input(VNA_UART_PORT);
  esp_err_t err = uart_set_baudrate(VNA_UART_PORT, 115200);
  if (err == ESP_OK)
    err = uart_set_parity(VNA_UART_PORT, UART_PARITY_EVEN);
  return err;
}

static esp_err_t raw_session_end(uint32_t baud)
{
  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  portENTER_CRITICAL(&bridge_state_lock);
  bool owns_uart = raw_session_owner == current_task;
  portEXIT_CRITICAL(&bridge_state_lock);
  if (!owns_uart)
    return ESP_ERR_INVALID_STATE;

  esp_err_t baud_err = uart_set_baudrate(VNA_UART_PORT, baud);
  esp_err_t parity_err = uart_set_parity(VNA_UART_PORT, UART_PARITY_DISABLE);
  uart_flush_input(VNA_UART_PORT);
  if (baud_err == ESP_OK && parity_err != ESP_OK)
    baud_err = parity_err;
  if (baud_err == ESP_OK)
    configured_baud = baud;

  portENTER_CRITICAL(&bridge_state_lock);
  raw_session_owner = NULL;
  raw_session_pending = false;
  last_non_status_activity_us = esp_timer_get_time();
  portEXIT_CRITICAL(&bridge_state_lock);
  xSemaphoreGive(uart_access_lock);
  set_serial_activity(false, UART_BRIDGE_SOURCE_HTTP);
  return baud_err;
}

esp_err_t uart_bridge_raw_session_release(void)
{
  return raw_session_end(configured_baud);
}

esp_err_t uart_bridge_bootloader_end(uint32_t baud)
{
  return raw_session_end(baud);
}

esp_err_t uart_bridge_raw_write(const uint8_t *data, size_t length,
                                uint32_t timeout_ms)
{
  if (data == NULL || length == 0 || timeout_ms == 0)
    return ESP_ERR_INVALID_ARG;
  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  portENTER_CRITICAL(&bridge_state_lock);
  bool owns_uart = raw_session_owner == current_task;
  portEXIT_CRITICAL(&bridge_state_lock);
  if (!owns_uart)
    return ESP_ERR_INVALID_STATE;
  int written = uart_write_bytes(VNA_UART_PORT, data, length);
  if (written != (int)length)
    return ESP_FAIL;
  return uart_wait_tx_done(VNA_UART_PORT, pdMS_TO_TICKS(timeout_ms));
}

esp_err_t uart_bridge_raw_read(uint8_t *data, size_t length,
                               uint32_t timeout_ms)
{
  if (data == NULL || length == 0 || timeout_ms == 0)
    return ESP_ERR_INVALID_ARG;
  TaskHandle_t current_task = xTaskGetCurrentTaskHandle();
  portENTER_CRITICAL(&bridge_state_lock);
  bool owns_uart = raw_session_owner == current_task;
  portEXIT_CRITICAL(&bridge_state_lock);
  if (!owns_uart)
    return ESP_ERR_INVALID_STATE;

  size_t received = 0;
  int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
  while (received < length) {
    int64_t remaining_us = deadline - esp_timer_get_time();
    if (remaining_us <= 0) {
      ESP_LOGW(TAG, "UART read timed out after %u of %u bytes",
               (unsigned)received, (unsigned)length);
      return ESP_ERR_TIMEOUT;
    }
    uint32_t remaining_ms = (uint32_t)((remaining_us + 999) / 1000);
    TickType_t wait_ticks = pdMS_TO_TICKS(remaining_ms);
    if (wait_ticks == 0)
      wait_ticks = 1;
    int count = uart_read_bytes(VNA_UART_PORT, data + received,
                                length - received, wait_ticks);
    if (count < 0)
      return ESP_FAIL;
    received += (size_t)count;
  }
  return ESP_OK;
}

esp_err_t uart_bridge_command(const char *command, char *response,
                              size_t response_size, uint32_t timeout_ms)
{
  return uart_bridge_console_command(command, response, response_size,
                                     timeout_ms, UART_BRIDGE_SOURCE_HTTP);
}

esp_err_t uart_bridge_console_command(const char *command, char *response,
                                      size_t response_size,
                                      uint32_t timeout_ms,
                                      uart_bridge_source_t source)
{
  if (command == NULL || response == NULL || response_size < 5 ||
      command_queue == NULL)
    return ESP_ERR_INVALID_ARG;
  response[0] = '\0';
  if (source != UART_BRIDGE_SOURCE_HTTP &&
      source != UART_BRIDGE_SOURCE_USB && source != UART_BRIDGE_SOURCE_TCP &&
      source != UART_BRIDGE_SOURCE_STATUS)
    return ESP_ERR_INVALID_ARG;
  if (source != UART_BRIDGE_SOURCE_HTTP &&
      source != UART_BRIDGE_SOURCE_STATUS &&
      !dipstick_command_is_allowed(command))
    return ESP_ERR_INVALID_ARG;

  uart_command_request_t request = {
    .command = command,
    .response = response,
    .response_size = response_size,
    .timeout_ms = timeout_ms,
    .source = source,
  };
  request.completed = xSemaphoreCreateBinary();
  if (request.completed == NULL)
    return ESP_ERR_NO_MEM;
  uart_command_request_t *request_ptr = &request;
  if (xQueueSend(command_queue, &request_ptr, pdMS_TO_TICKS(1000)) != pdTRUE) {
    vSemaphoreDelete(request.completed);
    return ESP_ERR_TIMEOUT;
  }
  xSemaphoreTake(request.completed, portMAX_DELAY);
  esp_err_t result = request.result;
  vSemaphoreDelete(request.completed);
  return result;
}


esp_err_t uart_bridge_status_command(const char *command,
                                     uint32_t timeout_ms)
{
  char response[256];
  return uart_bridge_console_command(command, response, sizeof(response),
                                     timeout_ms, UART_BRIDGE_SOURCE_STATUS);
}

void uart_bridge_get_activity(bool *busy, uart_bridge_source_t *source)
{
  portENTER_CRITICAL(&bridge_state_lock);
  if (busy != NULL)
    *busy = serial_busy;
  if (source != NULL)
    *source = serial_source;
  portEXIT_CRITICAL(&bridge_state_lock);
}

void uart_bridge_set_activity_callback(
    uart_bridge_activity_callback_t callback, void *context)
{
  portENTER_CRITICAL(&bridge_state_lock);
  activity_callback = callback;
  activity_callback_context = context;
  portEXIT_CRITICAL(&bridge_state_lock);
}

esp_err_t uart_bridge_console_read(uint64_t after, uint8_t *buffer,
                                   size_t capacity, size_t *length,
                                   uint64_t *next_cursor)
{
  if (buffer == NULL || capacity == 0 || length == NULL || next_cursor == NULL)
    return ESP_ERR_INVALID_ARG;

  portENTER_CRITICAL(&console_buffer_lock);
  *length = uart_console_ring_buffer_read(&console_buffer, after, buffer,
                                         capacity, next_cursor);
  portEXIT_CRITICAL(&console_buffer_lock);
  return ESP_OK;
}
