#include "serial_console.h"

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#include "auth.h"
#include "command_validation.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "serial_console_protocol.h"
#include "uart_bridge.h"

#define SERIAL_SETTINGS_NAMESPACE "dip_serial"
#define SERIAL_CONSOLE_RESPONSE_SIZE 16384U
#define SERIAL_CONSOLE_USB_TASK_STACK 4096U
#define SERIAL_CONSOLE_TCP_TASK_STACK 6144U
#define SERIAL_CONSOLE_SOCKET_TIMEOUT_MS 250U
#define SERIAL_CONSOLE_AUTH_TIMEOUT_MS 5000U
#define SERIAL_CONSOLE_TASK_PRIORITY (tskIDLE_PRIORITY + 1)

static const char *TAG = "serial_console";
static serial_console_settings_t current_settings;
static SemaphoreHandle_t settings_lock;
static bool initialized;
static bool started;
static bool usb_driver_installed_by_console;
static vprintf_like_t previous_log_output;
static bool usb_logs_suppressed;
static char usb_response[SERIAL_CONSOLE_RESPONSE_SIZE];
static char tcp_response[SERIAL_CONSOLE_RESPONSE_SIZE];

typedef bool (*console_write_fn)(void *context, const char *data,
                                 size_t length);

typedef struct {
  uart_bridge_source_t source;
  char *response;
  size_t response_size;
  console_write_fn write;
  void *write_context;
} console_line_context_t;

static int discard_usb_console_logs(const char *format, va_list args)
{
  (void)format;
  (void)args;
  return 0;
}

static void set_usb_log_output(bool suppress)
{
  if (suppress && !usb_logs_suppressed) {
    previous_log_output = esp_log_set_vprintf(discard_usb_console_logs);
    usb_logs_suppressed = true;
  } else if (!suppress && usb_logs_suppressed) {
    esp_log_set_vprintf(previous_log_output);
    usb_logs_suppressed = false;
  }
}

static bool usb_write_chunk(void *context, const char *data, size_t length)
{
  (void)context;
  return usb_serial_jtag_write_bytes(data, length, pdMS_TO_TICKS(1000)) ==
         (int)length;
}

static bool usb_write(void *context, const char *data, size_t length)
{
  return serial_console_write_chunked(data, length, usb_write_chunk, context);
}

static bool socket_write(void *context, const char *data, size_t length)
{
  int client = *(int *)context;
  size_t offset = 0;
  while (offset < length) {
    fd_set write_set;
    FD_ZERO(&write_set);
    FD_SET(client, &write_set);
    struct timeval wait = {.tv_sec = 2, .tv_usec = 0};
    int ready = select(client + 1, NULL, &write_set, NULL, &wait);
    if (ready <= 0)
      return false;
    int written = send(client, data + offset, length - offset, 0);
    if (written <= 0)
      return false;
    offset += (size_t)written;
  }
  return true;
}

static bool process_console_line(void *context, const char *line, bool invalid)
{
  console_line_context_t *console = context;
  static const char invalid_command[] = "ERR unsupported command\r\n";
  static const char command_error[] = "ERR STM32 command failed\r\n";
  static const char prompt[] = "\r\nch> ";
  if (invalid || !dipstick_command_is_allowed(line)) {
    return console->write(console->write_context, invalid_command,
                          sizeof(invalid_command) - 1) &&
           console->write(console->write_context, prompt, sizeof(prompt) - 1);
  }

  esp_err_t err = uart_bridge_console_command(
      line, console->response, console->response_size,
      dipstick_command_timeout_ms(line, CONFIG_DIPSTICK_COMMAND_TIMEOUT_MS),
      console->source);
  if (console->response[0] != '\0')
    if (!console->write(console->write_context, console->response,
                        strlen(console->response)))
      return false;
  if (err != ESP_OK &&
      !console->write(console->write_context, command_error,
                      sizeof(command_error) - 1))
    return false;
  return console->write(console->write_context, prompt, sizeof(prompt) - 1);
}

static void usb_console_task(void *context)
{
  (void)context;
  serial_console_line_state_t line = {0};
  uint8_t input[128];
  bool last_enabled = false;
  static const char ready[] = "STM32 NanoVNA-H4 console ready\r\nch> ";
  console_line_context_t command = {
    .source = UART_BRIDGE_SOURCE_USB,
    .response = usb_response,
    .response_size = sizeof(usb_response),
    .write = usb_write,
  };

  for (;;) {
    serial_console_settings_t settings;
    if (serial_console_settings_get(&settings) != ESP_OK) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (settings.usb_enabled != last_enabled) {
      while (usb_serial_jtag_read_bytes(input, sizeof(input), 0) > 0) {
      }
      set_usb_log_output(settings.usb_enabled);
      serial_console_line_reset(&line);
      last_enabled = settings.usb_enabled;
      if (last_enabled)
        usb_write(NULL, ready, sizeof(ready) - 1);
    }
    if (!settings.usb_enabled) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    int received = usb_serial_jtag_read_bytes(
        input, sizeof(input), pdMS_TO_TICKS(100));
    if (received > 0 &&
        !serial_console_line_feed(&line, input, (size_t)received,
                                  process_console_line, &command))
      serial_console_line_reset(&line);
  }
}

static bool tcp_settings_active(uint16_t port, bool auth_required)
{
  serial_console_settings_t settings;
  return serial_console_settings_get(&settings) == ESP_OK &&
         settings.tcp_enabled && settings.tcp_port == port &&
         settings.tcp_auth_required == auth_required;
}

static bool tcp_read_line(int client, int listener, uint16_t port,
                          bool auth_required, char *line, size_t line_size,
                          uint32_t timeout_ms)
{
  size_t length = 0;
  bool invalid = false;
  int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
  for (;;) {
    if (!tcp_settings_active(port, auth_required))
      return false;
    if (timeout_ms != 0 && esp_timer_get_time() >= deadline)
      return false;

    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(client, &read_set);
    FD_SET(listener, &read_set);
    struct timeval wait = {
      .tv_sec = 0,
      .tv_usec = SERIAL_CONSOLE_SOCKET_TIMEOUT_MS * 1000,
    };
    int max_fd = client > listener ? client : listener;
    int ready = select(max_fd + 1, &read_set, NULL, NULL, &wait);
    if (ready == 0 || (ready < 0 && errno == EINTR))
      continue;
    if (ready < 0)
      return false;
    if (FD_ISSET(listener, &read_set)) {
      int extra_client = accept(listener, NULL, NULL);
      if (extra_client >= 0)
        close(extra_client);
    }
    if (!FD_ISSET(client, &read_set))
      continue;

    char ch;
    int received = recv(client, &ch, 1, 0);
    if (received == 0)
      return false;
    if (received < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
        continue;
      return false;
    }
    if (ch == '\r' || ch == '\n') {
      if (invalid)
        return false;
      line[length] = '\0';
      return true;
    }
    if (ch < 0x20 || ch > 0x7e || length + 1 >= line_size)
      invalid = true;
    else if (!invalid)
      line[length++] = ch;
  }
}

static void serve_tcp_client(int client, int listener, uint16_t port,
                             const serial_console_settings_t *settings)
{
  struct timeval timeout = {
    .tv_sec = SERIAL_CONSOLE_SOCKET_TIMEOUT_MS / 1000,
    .tv_usec = (SERIAL_CONSOLE_SOCKET_TIMEOUT_MS % 1000) * 1000,
  };
  setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  timeout.tv_sec = 2;
  timeout.tv_usec = 0;
  setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

  static const char ready[] = "STM32 NanoVNA-H4 console ready\r\nch> ";
  static const char authenticated[] = "OK authenticated\r\nch> ";
  static const char unauthorized[] = "ERR unauthorized\r\n";
  char authenticated_token[DIPSTICK_AUTH_TOKEN_LENGTH + 1] = {0};
  if (settings->tcp_auth_required) {
    char auth_line[SERIAL_CONSOLE_PROTOCOL_LINE_SIZE];
    const char *token = NULL;
    bool authenticated_client = tcp_read_line(
        client, listener, port, settings->tcp_auth_required, auth_line,
        sizeof(auth_line),
        SERIAL_CONSOLE_AUTH_TIMEOUT_MS) &&
        serial_console_parse_auth_line(auth_line, &token) &&
        dipstick_auth_token_valid(token);
    if (!authenticated_client) {
      socket_write(&client, unauthorized, sizeof(unauthorized) - 1);
      return;
    }
    memcpy(authenticated_token, token, sizeof(authenticated_token));
    if (!socket_write(&client, authenticated, sizeof(authenticated) - 1))
      return;
  } else if (!socket_write(&client, ready, sizeof(ready) - 1)) {
    return;
  }

  serial_console_line_state_t line = {0};
  uint8_t input[128];
  console_line_context_t command = {
    .source = UART_BRIDGE_SOURCE_TCP,
    .response = tcp_response,
    .response_size = sizeof(tcp_response),
    .write = socket_write,
    .write_context = &client,
  };
  while (tcp_settings_active(port, settings->tcp_auth_required) &&
         (!settings->tcp_auth_required ||
          dipstick_auth_token_valid(authenticated_token))) {
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(client, &read_set);
    FD_SET(listener, &read_set);
    struct timeval wait = {
      .tv_sec = 0,
      .tv_usec = SERIAL_CONSOLE_SOCKET_TIMEOUT_MS * 1000,
    };
    int max_fd = client > listener ? client : listener;
    int ready = select(max_fd + 1, &read_set, NULL, NULL, &wait);
    if (ready == 0 || (ready < 0 && errno == EINTR))
      continue;
    if (ready < 0)
      break;
    if (FD_ISSET(listener, &read_set)) {
      int extra_client = accept(listener, NULL, NULL);
      if (extra_client >= 0)
        close(extra_client);
    }
    if (!FD_ISSET(client, &read_set))
      continue;
    int received = recv(client, input, sizeof(input), 0);
    if (received == 0)
      break;
    if (received < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
        continue;
      break;
    }
    if (!serial_console_line_feed(&line, input, (size_t)received,
                                  process_console_line, &command))
      break;
  }
}

static int create_tcp_listener(uint16_t port)
{
  int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (listener < 0)
    return -1;

  int reuse_address = 1;
  setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse_address,
             sizeof(reuse_address));
  struct sockaddr_in address = {
    .sin_family = AF_INET,
    .sin_port = htons(port),
    .sin_addr.s_addr = htonl(INADDR_ANY),
  };
  if (bind(listener, (struct sockaddr *)&address, sizeof(address)) != 0 ||
      listen(listener, 1) != 0) {
    close(listener);
    return -1;
  }
  return listener;
}

static void tcp_console_task(void *context)
{
  (void)context;
  for (;;) {
    serial_console_settings_t settings;
    if (serial_console_settings_get(&settings) != ESP_OK ||
        !settings.tcp_enabled) {
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }

    int listener = create_tcp_listener((uint16_t)settings.tcp_port);
    if (listener < 0) {
      ESP_LOGW(TAG, "Could not listen on TCP port %u", (unsigned)settings.tcp_port);
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    ESP_LOGI(TAG, "TCP STM32 console listening on port %u",
             (unsigned)settings.tcp_port);

    bool listener_active = true;
    while (listener_active &&
           tcp_settings_active((uint16_t)settings.tcp_port,
                               settings.tcp_auth_required)) {
      fd_set read_set;
      FD_ZERO(&read_set);
      FD_SET(listener, &read_set);
      struct timeval wait = {.tv_sec = 0, .tv_usec = 500000};
      int ready = select(listener + 1, &read_set, NULL, NULL, &wait);
      if (ready < 0) {
        if (errno == EINTR)
          continue;
        listener_active = false;
      } else if (ready > 0 && FD_ISSET(listener, &read_set)) {
        int client = accept(listener, NULL, NULL);
        if (client >= 0) {
          serial_console_settings_t client_settings;
          if (serial_console_settings_get(&client_settings) == ESP_OK &&
              client_settings.tcp_enabled &&
              client_settings.tcp_port == settings.tcp_port &&
              client_settings.tcp_auth_required ==
                  settings.tcp_auth_required)
            serve_tcp_client(client, listener, (uint16_t)settings.tcp_port,
                             &client_settings);
          close(client);
        }
      }
    }
    close(listener);
  }
}

static esp_err_t load_settings(serial_console_settings_t *settings)
{
  serial_console_settings_defaults(settings);
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(SERIAL_SETTINGS_NAMESPACE, NVS_READONLY, &nvs);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return ESP_OK;
  if (err != ESP_OK)
    return err;

  uint8_t value;
  err = nvs_get_u8(nvs, "usb", &value);
  if (err == ESP_OK) {
    if (value > 1)
      err = ESP_ERR_INVALID_STATE;
    else
      settings->usb_enabled = value != 0;
  } else if (err == ESP_ERR_NVS_NOT_FOUND) {
    err = ESP_OK;
  }
  if (err == ESP_OK) {
    err = nvs_get_u8(nvs, "tcp", &value);
    if (err == ESP_OK) {
      if (value > 1)
        err = ESP_ERR_INVALID_STATE;
      else
        settings->tcp_enabled = value != 0;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
      err = ESP_OK;
    }
  }
  if (err == ESP_OK) {
    uint16_t tcp_port;
    err = nvs_get_u16(nvs, "port", &tcp_port);
    if (err == ESP_OK)
      settings->tcp_port = tcp_port;
    else if (err == ESP_ERR_NVS_NOT_FOUND)
      err = ESP_OK;
  }
  if (err == ESP_OK) {
    err = nvs_get_u8(nvs, "auth", &value);
    if (err == ESP_OK) {
      if (value > 1)
        err = ESP_ERR_INVALID_STATE;
      else
        settings->tcp_auth_required = value != 0;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
      err = ESP_OK;
    }
  }
  nvs_close(nvs);

  if (err == ESP_ERR_NVS_TYPE_MISMATCH)
    err = ESP_ERR_INVALID_STATE;
  if (err == ESP_OK && !serial_console_settings_valid(settings))
    err = ESP_ERR_INVALID_STATE;
  if (err == ESP_ERR_INVALID_STATE) {
    ESP_LOGW(TAG, "Invalid saved serial settings; using defaults");
    serial_console_settings_defaults(settings);
    return ESP_OK;
  }
  return err;
}

static int persist_settings(void *context,
                            const serial_console_settings_t *settings)
{
  (void)context;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(SERIAL_SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;

  err = nvs_set_u8(nvs, "usb", settings->usb_enabled ? 1 : 0);
  if (err == ESP_OK)
    err = nvs_set_u8(nvs, "tcp", settings->tcp_enabled ? 1 : 0);
  if (err == ESP_OK)
    err = nvs_set_u16(nvs, "port", (uint16_t)settings->tcp_port);
  if (err == ESP_OK)
    err = nvs_set_u8(nvs, "auth", settings->tcp_auth_required ? 1 : 0);
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  return err;
}

esp_err_t serial_console_init(void)
{
  if (initialized)
    return ESP_OK;

  settings_lock = xSemaphoreCreateMutex();
  if (settings_lock == NULL)
    return ESP_ERR_NO_MEM;
  esp_err_t err = load_settings(&current_settings);
  if (err != ESP_OK) {
    vSemaphoreDelete(settings_lock);
    settings_lock = NULL;
    return err;
  }
  initialized = true;
  return ESP_OK;
}

esp_err_t serial_console_start(void)
{
  if (!initialized)
    return ESP_ERR_INVALID_STATE;
  if (started)
    return ESP_OK;

  if (!usb_serial_jtag_is_driver_installed()) {
    usb_serial_jtag_driver_config_t config =
        USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    esp_err_t err = usb_serial_jtag_driver_install(&config);
    if (err != ESP_OK)
      return err;
    usb_driver_installed_by_console = true;
  }
  usb_serial_jtag_vfs_use_driver();

  serial_console_settings_t settings;
  esp_err_t err = serial_console_settings_get(&settings);
  if (err != ESP_OK)
    goto start_failed;
  set_usb_log_output(settings.usb_enabled);

  TaskHandle_t usb_task = NULL;
  if (xTaskCreate(usb_console_task, "stm32_usb_console",
                  SERIAL_CONSOLE_USB_TASK_STACK, NULL,
                  SERIAL_CONSOLE_TASK_PRIORITY, &usb_task) != pdPASS) {
    err = ESP_ERR_NO_MEM;
    goto start_failed;
  }
  if (xTaskCreate(tcp_console_task, "stm32_tcp_console",
                  SERIAL_CONSOLE_TCP_TASK_STACK, NULL,
                  SERIAL_CONSOLE_TASK_PRIORITY, NULL) != pdPASS) {
    vTaskDelete(usb_task);
    err = ESP_ERR_NO_MEM;
    goto start_failed;
  }
  started = true;
  return ESP_OK;

start_failed:
  set_usb_log_output(false);
  if (usb_driver_installed_by_console) {
    usb_serial_jtag_driver_uninstall();
    usb_driver_installed_by_console = false;
  }
  return err;
}

esp_err_t serial_console_settings_get(serial_console_settings_t *settings)
{
  if (settings == NULL)
    return ESP_ERR_INVALID_ARG;
  if (!initialized)
    return ESP_ERR_INVALID_STATE;
  xSemaphoreTake(settings_lock, portMAX_DELAY);
  *settings = current_settings;
  xSemaphoreGive(settings_lock);
  return ESP_OK;
}

esp_err_t serial_console_settings_set(
    const serial_console_settings_t *settings)
{
  if (!initialized)
    return ESP_ERR_INVALID_STATE;
  if (!serial_console_settings_valid(settings))
    return ESP_ERR_INVALID_ARG;

  xSemaphoreTake(settings_lock, portMAX_DELAY);
  int result = serial_console_settings_apply(&current_settings, settings,
                                             persist_settings, NULL);
  xSemaphoreGive(settings_lock);
  return result == -1 ? ESP_ERR_INVALID_ARG : (esp_err_t)result;
}