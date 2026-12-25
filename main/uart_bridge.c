#include "uart_bridge.h"

#include <stdbool.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/soc_caps.h"

#define VNA_UART_PORT UART_NUM_1
#define UART_RX_BUFFER_SIZE 4096
#define UART_TX_BUFFER_SIZE 1024
#define UART_PROMPT "ch> "

static const char *TAG = "uart_bridge";
static uint32_t configured_baud;

typedef struct {
  const char *command;
  char *response;
  size_t response_size;
  uint32_t timeout_ms;
  esp_err_t result;
  SemaphoreHandle_t completed;
} uart_command_request_t;

static QueueHandle_t command_queue;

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

  static const char prompt[] = UART_PROMPT;
  size_t prompt_length = sizeof(prompt) - 1;
  size_t prompt_match = 0;
  size_t response_length = 0;
  bool overflow = false;
  int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
  uint8_t input[128];

  while (esp_timer_get_time() < deadline) {
    int received = uart_read_bytes(VNA_UART_PORT, input, sizeof(input),
                                   pdMS_TO_TICKS(100));
    for (int i = 0; i < received; i++) {
      char ch = (char)input[i];
      if (response_length + 1 < response_size)
        response[response_length++] = ch;
      else
        overflow = true;

      if (ch == prompt[prompt_match]) {
        prompt_match++;
      } else {
        prompt_match = ch == prompt[0] ? 1 : 0;
      }
      if (prompt_match == prompt_length) {
        if (!overflow) {
          response_length -= prompt_length;
          response[response_length] = '\0';
        }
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
    request->result = uart_bridge_execute(request->command, request->response,
                                          request->response_size,
                                          request->timeout_ms);
    xSemaphoreGive(request->completed);
  }
}

esp_err_t uart_bridge_init(void)
{
  configured_baud = CONFIG_DIPSTICK_UART_BAUD;
  const uart_config_t config = {
    .baud_rate = CONFIG_DIPSTICK_UART_BAUD,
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

  command_queue = xQueueCreate(4, sizeof(uart_command_request_t *));
  if (command_queue == NULL)
    return ESP_ERR_NO_MEM;

  BaseType_t core_id = SOC_CPU_CORES_NUM > 1 ? 1 : 0;
  if (xTaskCreatePinnedToCore(uart_worker_task, "stm32_uart", 4096, NULL, 5,
                              NULL, core_id) != pdPASS) {
    vQueueDelete(command_queue);
    command_queue = NULL;
    return ESP_ERR_NO_MEM;
  }
  ESP_LOGI(TAG, "UART worker started on CPU core %d", (int)core_id);
  return ESP_OK;
}

uint32_t uart_bridge_baud(void)
{
  return configured_baud;
}

esp_err_t uart_bridge_set_baud(uint32_t baud)
{
  esp_err_t err = uart_set_parity(VNA_UART_PORT, UART_PARITY_DISABLE);
  if (err == ESP_OK)
    err = uart_set_baudrate(VNA_UART_PORT, baud);
  if (err != ESP_OK)
    return err;
  uart_flush_input(VNA_UART_PORT);
  configured_baud = baud;
  return ESP_OK;
}

esp_err_t uart_bridge_bootloader_begin(void)
{
  uart_flush_input(VNA_UART_PORT);
  esp_err_t err = uart_set_baudrate(VNA_UART_PORT, 115200);
  if (err == ESP_OK)
    err = uart_set_parity(VNA_UART_PORT, UART_PARITY_EVEN);
  if (err != ESP_OK) {
    uart_set_parity(VNA_UART_PORT, UART_PARITY_DISABLE);
    uart_set_baudrate(VNA_UART_PORT, configured_baud);
    uart_flush_input(VNA_UART_PORT);
  }
  return err;
}

esp_err_t uart_bridge_bootloader_end(uint32_t baud)
{
  esp_err_t baud_err = uart_set_baudrate(VNA_UART_PORT, baud);
  esp_err_t parity_err = uart_set_parity(VNA_UART_PORT, UART_PARITY_DISABLE);
  uart_flush_input(VNA_UART_PORT);
  if (baud_err != ESP_OK)
    return baud_err;
  if (parity_err != ESP_OK)
    return parity_err;
  configured_baud = baud;
  return ESP_OK;
}

esp_err_t uart_bridge_raw_write(const uint8_t *data, size_t length,
                                uint32_t timeout_ms)
{
  if (data == NULL || length == 0 || timeout_ms == 0)
    return ESP_ERR_INVALID_ARG;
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
    int count = uart_read_bytes(VNA_UART_PORT, data + received,
                                length - received,
                                pdMS_TO_TICKS(remaining_ms));
    if (count < 0)
      return ESP_FAIL;
    received += (size_t)count;
  }
  return ESP_OK;
}

esp_err_t uart_bridge_command(const char *command, char *response,
                              size_t response_size, uint32_t timeout_ms)
{
  if (command == NULL || response == NULL || response_size < 5 ||
      command_queue == NULL)
    return ESP_ERR_INVALID_ARG;

  uart_command_request_t request = {
    .command = command,
    .response = response,
    .response_size = response_size,
    .timeout_ms = timeout_ms,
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
