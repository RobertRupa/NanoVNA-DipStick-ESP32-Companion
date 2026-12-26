#include "web_server.h"

#include <stdbool.h>
#include <stdio.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "command_validation.h"
#include "cJSON.h"
#include "dipstick_service.h"
#include "dipstick_sd_config.h"
#include "mcp_server.h"
#include "mcp_settings.h"
#include "auth.h"
#include "battery_monitor.h"
#include "captive_http_policy.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_private/esp_clk.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_partition.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "stm32_bootloader.h"
#include "stm32_control.h"
#include "serial_console.h"
#include "uart_bridge.h"
#include "wifi_manager.h"
#include "wiki_server.h"
#include "xiao_c5_user_led.h"

#define COMMAND_BODY_MAX 256
#define COMMAND_RESPONSE_MAX 16384
#define AUTH_HEADER_MAX 64
#define FEATURE_BODY_MAX 2048
#define SERIAL_CONSOLE_READ_SIZE 1024U
#define MULTI_SCAN_BANDS_MAX 10
#define MULTI_SCAN_POINTS_MAX 51
#define CAPABILITIES_TIMEOUT_MS 5000
#define CAPABILITIES_LOCK_TIMEOUT_MS 5000
#define CAPABILITIES_TASK_STACK_SIZE 6144
#define H4_REQUEST_TASK_STACK_SIZE 12288
#define STM32_UPDATE_TASK_STACK_SIZE 12288
#define STM32_UPLOAD_FIXED_HEADER_SIZE 8U
#define STM32_UPLOAD_SEGMENT_ENTRY_SIZE 8U
#define STM32_UPLOAD_MAX_BODY_SIZE \
  (STM32_BOOTLOADER_MAX_IMAGE_SIZE + STM32_UPLOAD_FIXED_HEADER_SIZE + \
   STM32_BOOTLOADER_MAX_SEGMENTS * STM32_UPLOAD_SEGMENT_ENTRY_SIZE)

typedef enum {
  CAPABILITIES_EMPTY,
  CAPABILITIES_LOADING,
  CAPABILITIES_READY,
  CAPABILITIES_FAILED,
} capabilities_state_t;

static const char *TAG = "web_server";
static httpd_handle_t server;
static dipstick_capabilities_t startup_capabilities;
static bool startup_capabilities_loaded;
static SemaphoreHandle_t capabilities_lock;
static SemaphoreHandle_t h4_operation_lock;
static capabilities_state_t capabilities_state;
static int capabilities_error;
typedef esp_err_t (*h4_request_handler_t)(httpd_req_t *request);
typedef struct {
  httpd_req_t *request;
  h4_request_handler_t handler;
} h4_async_request_t;
typedef struct {
  h4_request_handler_t handler;
} h4_async_route_t;
typedef struct {
  httpd_req_t *request;
  size_t image_size;
  size_t remaining;
  size_t segment_count;
  stm32_image_segment_t segments[STM32_BOOTLOADER_MAX_SEGMENTS];
} stm32_update_request_t;
extern const unsigned char webgui_html_start[] asm("_binary_webgui_html_start");
extern const unsigned char dipdesk_html_start[] asm("_binary_dipdesk_html_start");
static esp_err_t send_json(httpd_req_t *request, cJSON *json);

static esp_err_t send_error(httpd_req_t *request, const char *status,
                            const char *message)
{
  httpd_resp_set_status(request, status);
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, message);
}

static void add_ota_cors_headers(httpd_req_t *request)
{
  httpd_resp_set_hdr(request, "Access-Control-Allow-Origin", "*");
}

static esp_err_t ota_cors_preflight_handler(httpd_req_t *request)
{
  char requested_method[8];
  if (httpd_req_get_hdr_value_len(request, "Access-Control-Request-Method") >=
          sizeof(requested_method) ||
      httpd_req_get_hdr_value_str(request, "Access-Control-Request-Method",
                                  requested_method,
                                  sizeof(requested_method)) != ESP_OK ||
      strcmp(requested_method, "POST") != 0)
    return send_error(request, "403 Forbidden",
                      "{\"error\":\"requested method not allowed\"}");

  add_ota_cors_headers(request);
  httpd_resp_set_hdr(request, "Access-Control-Allow-Methods", "POST, OPTIONS");
  httpd_resp_set_hdr(request, "Access-Control-Allow-Headers",
                     "Authorization, Content-Type");
  httpd_resp_set_hdr(request, "Access-Control-Allow-Private-Network", "true");
  httpd_resp_set_hdr(request, "Access-Control-Max-Age", "600");
  httpd_resp_set_status(request, "204 No Content");
  return httpd_resp_send(request, NULL, 0);
}

static esp_err_t send_stm32_request_error(httpd_req_t *request,
                                          const char *status,
                                          const char *message)
{
  httpd_resp_set_hdr(request, "Connection", "close");
  return send_error(request, status, message);
}

static bool request_authorized(httpd_req_t *request)
{
  size_t header_length = httpd_req_get_hdr_value_len(request, "Authorization");
  if (header_length == 0 || header_length >= AUTH_HEADER_MAX)
    return false;

  char header[AUTH_HEADER_MAX];
  if (httpd_req_get_hdr_value_str(request, "Authorization", header,
                                  sizeof(header)) != ESP_OK)
    return false;

  static const char bearer[] = "Bearer ";
  size_t token_length = DIPSTICK_AUTH_TOKEN_LENGTH;
  if (header_length != sizeof(bearer) - 1 + token_length ||
      memcmp(header, bearer, sizeof(bearer) - 1) != 0)
    return false;

  const char *provided_token = header + sizeof(bearer) - 1;
  return dipstick_auth_token_valid(provided_token);
}

static bool require_authorization(httpd_req_t *request)
{
  if (request_authorized(request))
    return true;
  httpd_resp_set_hdr(request, "WWW-Authenticate", "Bearer");
  send_error(request, "401 Unauthorized", "{\"error\":\"unauthorized\"}");
  return false;
}

static bool h4_sd_files_available(void)
{
  bool available = false;
  if (capabilities_lock != NULL &&
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
    available = capabilities_state == CAPABILITIES_READY &&
                startup_capabilities_loaded &&
                (startup_capabilities.features & DIPSTICK_FEATURE_SD_FILES) != 0;
    xSemaphoreGive(capabilities_lock);
  }
  return available;
}

static bool h4_sd_info_available(void)
{
  bool available = false;
  if (capabilities_lock != NULL &&
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
    available = capabilities_state == CAPABILITIES_READY &&
                startup_capabilities_loaded &&
                (startup_capabilities.features & DIPSTICK_FEATURE_SD_INFO) != 0;
    xSemaphoreGive(capabilities_lock);
  }
  return available;
}

static bool is_sd_access_command(const char *command)
{
  if (command == NULL)
    return false;
  const char *cursor = command;
  while (*cursor == ' ')
    cursor++;
  if (strncmp(cursor, "dtapi", 5) != 0 || cursor[5] != ' ')
    return false;
  cursor += 5;
  while (*cursor == ' ')
    cursor++;
  return strncmp(cursor, "sd ", 3) == 0;
}

static bool is_sd_info_command(const char *command)
{
  if (!is_sd_access_command(command))
    return false;
  const char *cursor = strstr(command, "sd ");
  if (cursor == NULL)
    return false;
  cursor += 3;
  while (*cursor == ' ')
    cursor++;
  return strncmp(cursor, "info", 4) == 0 &&
         (cursor[4] == '\0' || cursor[4] == ' ');
}

static esp_err_t index_handler(httpd_req_t *request)
{
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, (const char *)webgui_html_start,
                         HTTPD_RESP_USE_STRLEN);
}

static esp_err_t dipdesk_handler(httpd_req_t *request)
{
  if (strcmp(request->uri, "/dipdesk") != 0 &&
      strcmp(request->uri, "/dipdesk/") != 0)
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                               "resource not found");
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, (const char *)dipdesk_html_start,
                         HTTPD_RESP_USE_STRLEN);
}

static esp_err_t captive_portal_handler(httpd_req_t *request)
{
  if (!captive_http_should_redirect(wifi_manager_access_point_active(),
                                    request->uri))
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                               "resource not found");

  httpd_resp_set_status(request, "302 Found");
  httpd_resp_set_hdr(request, "Location", "http://192.168.4.1/");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  if (request->method == HTTP_HEAD)
    return httpd_resp_send(request, NULL, 0);
  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(request, "Open http://192.168.4.1/ to sign in.");
}

static esp_err_t status_handler(httpd_req_t *request)
{
  const esp_app_desc_t *app = esp_app_get_description();
  cJSON *status = cJSON_CreateObject();
  if (status == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");

  cJSON_AddStringToObject(status, "device", "NanoVNA-DipStick");
  cJSON_AddStringToObject(status, "target", CONFIG_IDF_TARGET);
  cJSON_AddStringToObject(status, "version", app->version);
  cJSON_AddNumberToObject(status, "uart_baud", uart_bridge_baud());
  cJSON_AddStringToObject(status, "uart", "configured");
  cJSON_AddBoolToObject(status, "credentials_default",
                        dipstick_auth_credentials_default());
  if (dipstick_auth_credentials_default())
    cJSON_AddStringToObject(status, "default_username", CONFIG_DIPSTICK_LOGIN);
  cJSON_AddBoolToObject(status, "stm32_control_available",
                        stm32_control_available());
  cJSON_AddNumberToObject(status, "stm32_boot0_gpio",
                          CONFIG_DIPSTICK_STM32_BOOT0_GPIO);
  cJSON_AddNumberToObject(status, "stm32_nrst_gpio",
                          CONFIG_DIPSTICK_STM32_NRST_GPIO);
  char *json = cJSON_PrintUnformatted(status);
  cJSON_Delete(status);
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  httpd_resp_set_type(request, "application/json");
  esp_err_t err = httpd_resp_sendstr(request, json);
  free(json);
  return err;
}

#if CONFIG_IDF_TARGET_ESP32C5
static esp_err_t battery_status_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  battery_status_t battery = {0};
  esp_err_t err = battery_monitor_read(&battery);
  if (err != ESP_OK)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"battery telemetry unavailable\"}");

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddNumberToObject(json, "battery_voltage_mv", battery.voltage_mv);
  cJSON_AddBoolToObject(json, "battery_present", battery.battery_present);
  cJSON_AddBoolToObject(json, "charging_status_available", false);
  cJSON_AddStringToObject(json, "charging_status", "unavailable");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return send_json(request, json);
}
#endif

static const char *reset_reason_name(esp_reset_reason_t reason)
{
  switch (reason) {
    case ESP_RST_UNKNOWN: return "unknown";
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external reset";
    case ESP_RST_SW: return "software reset";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO reset";
    case ESP_RST_USB: return "USB reset";
    case ESP_RST_JTAG: return "JTAG reset";
    case ESP_RST_EFUSE: return "eFuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lockup";
    default: return "unknown";
  }
}

static const char *partition_type_name(esp_partition_type_t type)
{
  switch (type) {
    case ESP_PARTITION_TYPE_APP: return "app";
    case ESP_PARTITION_TYPE_DATA: return "data";
    case ESP_PARTITION_TYPE_BOOTLOADER: return "bootloader";
    case ESP_PARTITION_TYPE_PARTITION_TABLE: return "partition table";
    default: return "unknown";
  }
}

static const char *chip_model_name(esp_chip_model_t model)
{
  switch (model) {
    case CHIP_ESP32: return "ESP32";
    case CHIP_ESP32S2: return "ESP32-S2";
    case CHIP_ESP32S3: return "ESP32-S3";
    case CHIP_ESP32C3: return "ESP32-C3";
    case CHIP_ESP32C2: return "ESP32-C2";
    case CHIP_ESP32C6: return "ESP32-C6";
    case CHIP_ESP32H2: return "ESP32-H2";
    case CHIP_ESP32P4: return "ESP32-P4";
    case CHIP_ESP32C61: return "ESP32-C61";
    case CHIP_ESP32C5: return "ESP32-C5";
    case CHIP_ESP32H21: return "ESP32-H21";
    case CHIP_ESP32H4: return "ESP32-H4";
    default: return "Unknown ESP32";
  }
}

static const char *chip_wireless_name(void)
{
#if defined(CONFIG_IDF_TARGET_ESP32C5)
  return "2.4/5 GHz Wi-Fi 6, Bluetooth LE";
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
  return "2.4 GHz Wi-Fi 6, Bluetooth LE, IEEE 802.15.4";
#elif defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32S3)
  return "2.4 GHz Wi-Fi, Bluetooth LE";
#else
  return "See chip feature list";
#endif
}

static void add_chip_features(cJSON *json, uint32_t features)
{
  cJSON *items = cJSON_AddArrayToObject(json, "features");
  if (items == NULL)
    return;
  if (features & CHIP_FEATURE_EMB_FLASH)
    cJSON_AddItemToArray(items, cJSON_CreateString("embedded flash"));
  if (features & CHIP_FEATURE_WIFI_BGN)
    cJSON_AddItemToArray(items, cJSON_CreateString("2.4 GHz Wi-Fi"));
  if (features & CHIP_FEATURE_BLE)
    cJSON_AddItemToArray(items, cJSON_CreateString("Bluetooth LE"));
  if (features & CHIP_FEATURE_BT)
    cJSON_AddItemToArray(items, cJSON_CreateString("Bluetooth Classic"));
  if (features & CHIP_FEATURE_IEEE802154)
    cJSON_AddItemToArray(items, cJSON_CreateString("IEEE 802.15.4"));
  if (features & CHIP_FEATURE_EMB_PSRAM)
    cJSON_AddItemToArray(items, cJSON_CreateString("embedded PSRAM"));
}

static esp_err_t board_info_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  esp_chip_info_t chip;
  esp_chip_info(&chip);
  const esp_app_desc_t *app = esp_app_get_description();
  const uint32_t cpu_mhz = esp_clk_cpu_freq() / 1000000U;
#if defined(CONFIG_IDF_TARGET_ESP32C5) || defined(CONFIG_IDF_TARGET_ESP32S3)
  const uint32_t cpu_max_mhz = 240U;
#elif defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6)
  const uint32_t cpu_max_mhz = 160U;
#else
  const uint32_t cpu_max_mhz = cpu_mhz;
#endif
  const uint32_t internal_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  const uint32_t psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  uint32_t flash_size = 0;
  (void)esp_flash_get_physical_size(NULL, &flash_size);
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *boot = esp_ota_get_boot_partition();

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");

  cJSON_AddStringToObject(json, "target", CONFIG_IDF_TARGET);
  cJSON_AddStringToObject(json, "chip_model", chip_model_name(chip.model));
  cJSON_AddStringToObject(json, "wireless", chip_wireless_name());
  cJSON_AddNumberToObject(json, "chip_revision", chip.revision);
  cJSON_AddNumberToObject(json, "cores", chip.cores);
  cJSON_AddNumberToObject(json, "chip_features", chip.features);
  add_chip_features(json, chip.features);
  cJSON_AddNumberToObject(json, "cpu_mhz", cpu_mhz);
  cJSON_AddNumberToObject(json, "cpu_max_mhz", cpu_max_mhz);
  cJSON_AddStringToObject(json, "firmware_project", app->project_name);
  cJSON_AddStringToObject(json, "firmware_version", app->version);
  cJSON_AddStringToObject(json, "firmware_build_date", app->date);
  cJSON_AddStringToObject(json, "firmware_build_time", app->time);
  cJSON_AddStringToObject(json, "idf_version", esp_get_idf_version());
  cJSON_AddNumberToObject(json, "firmware_secure_version", app->secure_version);
  cJSON_AddNumberToObject(json, "uptime_seconds",
                          (double)(esp_timer_get_time() / 1000000));
  cJSON_AddStringToObject(json, "reset_reason",
                          reset_reason_name(esp_reset_reason()));
  cJSON_AddNumberToObject(json, "internal_heap_total",
                          heap_caps_get_total_size(internal_caps));
  cJSON_AddNumberToObject(json, "internal_heap_free",
                          heap_caps_get_free_size(internal_caps));
  cJSON_AddNumberToObject(json, "internal_heap_min_free",
                          heap_caps_get_minimum_free_size(internal_caps));
  cJSON_AddNumberToObject(json, "internal_heap_largest_free",
                          heap_caps_get_largest_free_block(internal_caps));
  cJSON_AddNumberToObject(json, "psram_total",
                          heap_caps_get_total_size(psram_caps));
  cJSON_AddNumberToObject(json, "psram_free",
                          heap_caps_get_free_size(psram_caps));
  cJSON_AddNumberToObject(json, "psram_min_free",
                          heap_caps_get_minimum_free_size(psram_caps));
  cJSON_AddNumberToObject(json, "psram_largest_free",
                          heap_caps_get_largest_free_block(psram_caps));
  cJSON_AddNumberToObject(json, "flash_size", flash_size);
  cJSON_AddNumberToObject(json, "uart_tx_gpio", CONFIG_DIPSTICK_UART_TX_GPIO);
  cJSON_AddNumberToObject(json, "uart_rx_gpio", CONFIG_DIPSTICK_UART_RX_GPIO);
  cJSON_AddNumberToObject(json, "uart_baud", uart_bridge_baud());
  cJSON_AddNumberToObject(json, "stm32_boot0_gpio",
                          CONFIG_DIPSTICK_STM32_BOOT0_GPIO);
  cJSON_AddNumberToObject(json, "stm32_nrst_gpio",
                          CONFIG_DIPSTICK_STM32_NRST_GPIO);
  cJSON_AddStringToObject(json, "running_partition",
                          running != NULL ? running->label : "unknown");
  cJSON_AddStringToObject(json, "boot_partition",
                          boot != NULL ? boot->label : "unknown");

  cJSON *partitions = cJSON_AddArrayToObject(json, "partitions");
  if (partitions == NULL) {
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  esp_partition_iterator_t iterator = esp_partition_find(
      ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
  while (iterator != NULL) {
    const esp_partition_t *partition = esp_partition_get(iterator);
    if (partition != NULL) {
      cJSON *item = cJSON_CreateObject();
      if (item == NULL) {
        esp_partition_iterator_release(iterator);
        cJSON_Delete(json);
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "out of memory");
      }
      cJSON_AddStringToObject(item, "label", partition->label);
      cJSON_AddStringToObject(item, "type",
                              partition_type_name(partition->type));
      cJSON_AddNumberToObject(item, "subtype", partition->subtype);
      cJSON_AddNumberToObject(item, "address", partition->address);
      cJSON_AddNumberToObject(item, "size", partition->size);
      cJSON_AddNumberToObject(item, "erase_size", partition->erase_size);
      cJSON_AddBoolToObject(item, "encrypted", partition->encrypted);
      cJSON_AddBoolToObject(item, "readonly", partition->readonly);
      cJSON_AddBoolToObject(item, "running",
                            running != NULL &&
                            partition->address == running->address);
      cJSON_AddBoolToObject(item, "boot",
                            boot != NULL && partition->address == boot->address);
      cJSON_AddItemToArray(partitions, item);
    }
    iterator = esp_partition_next(iterator);
  }
  return send_json(request, json);
}

static esp_err_t command_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;
  if (request->content_len == 0 || request->content_len > COMMAND_BODY_MAX)
    return send_error(request, "413 Payload Too Large", "{\"error\":\"invalid request size\"}");

  char body[COMMAND_BODY_MAX + 1];
  size_t received = 0;
  while (received < request->content_len) {
    int count = httpd_req_recv(request, body + received,
                               request->content_len - received);
    if (count <= 0)
      return ESP_FAIL;
    received += count;
  }
  body[received] = '\0';

  cJSON *json = cJSON_ParseWithLength(body, received);
  if (json == NULL)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON\"}");
  cJSON *command_item = cJSON_GetObjectItemCaseSensitive(json, "command");
  if (!cJSON_IsString(command_item) ||
      !dipstick_command_is_allowed(command_item->valuestring)) {
    cJSON_Delete(json);
    return send_error(request, "400 Bad Request", "{\"error\":\"unsupported command\"}");
  }
  if (is_sd_access_command(command_item->valuestring) &&
      ((is_sd_info_command(command_item->valuestring) &&
        !h4_sd_info_available()) ||
       (!is_sd_info_command(command_item->valuestring) &&
        !h4_sd_files_available()))) {
    cJSON_Delete(json);
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"H4 capabilities have not confirmed this SD feature\"}");
  }

  char *response = malloc(COMMAND_RESPONSE_MAX);
  if (response == NULL) {
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  esp_err_t err = uart_bridge_command(command_item->valuestring, response,
                                      COMMAND_RESPONSE_MAX,
                                      dipstick_command_timeout_ms(
                                        command_item->valuestring,
                                        CONFIG_DIPSTICK_COMMAND_TIMEOUT_MS));
  if (err != ESP_OK) {
    free(response);
    cJSON_Delete(json);
    if (err == ESP_ERR_TIMEOUT)
      return send_error(request, "504 Gateway Timeout", "{\"error\":\"NanoVNA UART timeout\"}");
    if (err == ESP_ERR_INVALID_SIZE)
      return send_error(request, "502 Bad Gateway", "{\"error\":\"response too large\"}");
    return send_error(request, "502 Bad Gateway", "{\"error\":\"NanoVNA UART error\"}");
  }

  cJSON *result = cJSON_CreateObject();
  if (result == NULL) {
    free(response);
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  cJSON_AddStringToObject(result, "command", command_item->valuestring);
  cJSON_AddStringToObject(result, "output", response);
  free(response);
  cJSON_Delete(json);
  char *result_text = cJSON_PrintUnformatted(result);
  cJSON_Delete(result);
  if (result_text == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  httpd_resp_set_type(request, "application/json");
  err = httpd_resp_sendstr(request, result_text);
  free(result_text);
  return err;
}

static int service_uart(void *context, const char *command, char *response,
                        size_t response_size, uint32_t timeout_ms)
{
  (void)context;
  esp_err_t err = uart_bridge_command(command, response, response_size, timeout_ms);
  if (err == ESP_OK) return DIPSTICK_OK;
  if (err == ESP_ERR_TIMEOUT) return DIPSTICK_ERR_TIMEOUT;
  if (err == ESP_ERR_INVALID_SIZE) return DIPSTICK_ERR_OVERFLOW;
  return DIPSTICK_ERR_TRANSPORT;
}

static void capabilities_refresh_task(void *context)
{
  (void)context;
  dipstick_capabilities_t *capabilities = malloc(sizeof(*capabilities));
  int result = DIPSTICK_ERR_OVERFLOW;
  if (capabilities != NULL) {
    if (h4_operation_lock == NULL) {
      result = DIPSTICK_ERR_TRANSPORT;
    } else if (xSemaphoreTake(h4_operation_lock,
                              pdMS_TO_TICKS(CAPABILITIES_LOCK_TIMEOUT_MS)) == pdTRUE) {
      result = dipstick_service_capabilities_timeout(capabilities,
                                                      CAPABILITIES_TIMEOUT_MS);
      xSemaphoreGive(h4_operation_lock);
    } else {
      result = DIPSTICK_ERR_TIMEOUT;
    }
  }

  if (capabilities_lock != NULL &&
      xSemaphoreTake(capabilities_lock, portMAX_DELAY) == pdTRUE) {
    if (result == DIPSTICK_OK) {
      startup_capabilities = *capabilities;
      startup_capabilities_loaded = true;
      capabilities_state = CAPABILITIES_READY;
      capabilities_error = DIPSTICK_OK;
      ESP_LOGI(TAG, "Loaded STM32 capabilities: %u bands, features 0x%lx",
               (unsigned)capabilities->band_count,
               (unsigned long)capabilities->features);
    } else {
      capabilities_state = CAPABILITIES_FAILED;
      capabilities_error = result;
      ESP_LOGW(TAG, "STM32 capability query failed (%d)", result);
    }
    xSemaphoreGive(capabilities_lock);
  }
  free(capabilities);
  vTaskDelete(NULL);
}

static bool schedule_capabilities_refresh(bool force)
{
  if (capabilities_lock == NULL ||
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) != pdTRUE)
    return false;

  if (capabilities_state == CAPABILITIES_LOADING ||
      (capabilities_state == CAPABILITIES_READY && !force)) {
    xSemaphoreGive(capabilities_lock);
    return true;
  }

  capabilities_state = CAPABILITIES_LOADING;
  capabilities_error = DIPSTICK_OK;
  BaseType_t created = xTaskCreate(capabilities_refresh_task,
                                   "h4_capabilities",
                                   CAPABILITIES_TASK_STACK_SIZE, NULL,
                                   tskIDLE_PRIORITY + 1, NULL);
  if (created != pdPASS) {
    capabilities_state = CAPABILITIES_FAILED;
    capabilities_error = DIPSTICK_ERR_OVERFLOW;
    xSemaphoreGive(capabilities_lock);
    return false;
  }

  xSemaphoreGive(capabilities_lock);
  return true;
}

static const char *capabilities_error_message(int error)
{
  switch (error) {
    case DIPSTICK_ERR_TIMEOUT:
      return "NanoVNA STM32 capability request timed out; another H4 operation may still be in progress.";
    case DIPSTICK_ERR_PROTOCOL:
      return "NanoVNA STM32 returned an unsupported capabilities response.";
    case DIPSTICK_ERR_OVERFLOW:
      return "Not enough memory to read NanoVNA STM32 capabilities.";
    default:
      return "Could not communicate with NanoVNA STM32 over UART.";
  }
}

static const char *capabilities_diagnostic(void)
{
  return "On the H4, select Settings > Serial > Serial (USB mode does not send the console to the ESP32); use 115200 baud. Also check that the NanoVNA-H4 is running the ESP32-enabled DipStick firmware (not the STM32 ROM bootloader), UART TX/RX are crossed, both devices share common ground and power, and the configured UART pins match.";
}

static esp_err_t send_json(httpd_req_t *request, cJSON *json)
{
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  char *text = cJSON_PrintUnformatted(json);
  cJSON_Delete(json);
  if (text == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  esp_err_t err = httpd_resp_sendstr(request, text);
  free(text);
  return err;
}

static esp_err_t send_service_error(httpd_req_t *request, int error)
{
  switch (error) {
    case DIPSTICK_ERR_INVALID:
      return send_error(request, "400 Bad Request", "{\"error\":\"invalid DipStick request\"}");
    case DIPSTICK_ERR_NOT_FOUND:
      return send_error(request, "404 Not Found", "{\"error\":\"saved result not found\"}");
    case DIPSTICK_ERR_NO_RESULT:
      return send_error(request, "409 Conflict", "{\"error\":\"no current analysis to save\"}");
    case DIPSTICK_ERR_TIMEOUT:
      return send_error(request, "504 Gateway Timeout", "{\"error\":\"NanoVNA UART timeout\"}");
    case DIPSTICK_ERR_OVERFLOW:
      return send_error(request, "502 Bad Gateway", "{\"error\":\"NanoVNA response too large\"}");
    default:
      return send_error(request, "502 Bad Gateway", "{\"error\":\"NanoVNA UART or protocol error\"}");
  }
}

static int receive_json(httpd_req_t *request, cJSON **json)
{
  if (request->content_len == 0 || request->content_len > FEATURE_BODY_MAX)
    return DIPSTICK_ERR_INVALID;
  char body[FEATURE_BODY_MAX + 1];
  size_t received = 0;
  while (received < request->content_len) {
    int count = httpd_req_recv(request, body + received,
                               request->content_len - received);
    if (count <= 0)
      return DIPSTICK_ERR_TRANSPORT;
    received += (size_t)count;
  }
  body[received] = '\0';
  *json = cJSON_ParseWithLength(body, received);
  if (*json == NULL)
    return DIPSTICK_ERR_INVALID;
  if (!cJSON_IsObject(*json)) {
    cJSON_Delete(*json);
    *json = NULL;
    return DIPSTICK_ERR_INVALID;
  }
  return DIPSTICK_OK;
}

static bool json_u32(const cJSON *item, uint32_t *value)
{
  if (!cJSON_IsNumber(item) || value == NULL)
    return false;
  double number = item->valuedouble;
  if (!(number >= 0.0) || number > UINT32_MAX || number != (double)(uint64_t)number)
    return false;
  *value = (uint32_t)number;
  return true;
}

static bool json_bool(const cJSON *object, const char *name, bool *value)
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (!cJSON_IsBool(item))
    return false;
  *value = cJSON_IsTrue(item);
  return true;
}

static bool json_string(const cJSON *object, const char *name,
                        const char **value);

static void secure_clear(void *buffer, size_t length)
{
  volatile uint8_t *bytes = buffer;
  while (length-- > 0)
    *bytes++ = 0;
}

static bool sd_files_supported(void)
{
  bool supported = false;
  if (capabilities_lock != NULL &&
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
    supported = capabilities_state == CAPABILITIES_READY &&
                startup_capabilities_loaded &&
                (startup_capabilities.features & DIPSTICK_FEATURE_SD_FILES) != 0;
    xSemaphoreGive(capabilities_lock);
  }
  return supported;
}

static esp_err_t require_sd_files(httpd_req_t *request)
{
  if (sd_files_supported())
    return ESP_OK;
  send_error(request, "503 Service Unavailable",
             "{\"error\":\"H4 firmware must advertise DTAPI sd_files support\"}");
  return ESP_FAIL;
}

static esp_err_t send_sd_service_error(httpd_req_t *request, int error)
{
  switch (error) {
    case DIPSTICK_ERR_INVALID:
      return send_error(request, "400 Bad Request",
                        "{\"error\":\"invalid SD card request\"}");
    case DIPSTICK_ERR_NOT_FOUND:
      return send_error(request, "404 Not Found",
                        "{\"error\":\"SD card file not found\"}");
    case DIPSTICK_ERR_TIMEOUT:
      return send_error(request, "504 Gateway Timeout",
                        "{\"error\":\"H4 SD card operation timed out\"}");
    case DIPSTICK_ERR_OVERFLOW:
      return send_error(request, "413 Content Too Large",
                        "{\"error\":\"SD card file exceeds the 4096-byte limit\"}");
    default:
      return send_error(request, "502 Bad Gateway",
                        "{\"error\":\"H4 SD file protocol failed; verify sd_files firmware support\"}");
  }
}

static int read_sd_file(const char *name, uint8_t *data, size_t *length)
{
  return dipstick_service_sd_read(name, data, DIPSTICK_SD_FILE_MAX_BYTES,
                                  length);
}

static esp_err_t sd_files_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;
  bool files_supported = h4_sd_files_available();
  bool info_supported = h4_sd_info_available();
  if (!files_supported && !info_supported)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"H4 capabilities have not confirmed SD-card information or file access\"}");

  dipstick_sd_list_t list = {0};
  int status = files_supported ? dipstick_service_sd_list(&list) : DIPSTICK_OK;
  if (status != DIPSTICK_OK)
    return send_sd_service_error(request, status);
  cJSON *json = cJSON_CreateObject();
  cJSON *files = cJSON_CreateArray();
  if (json == NULL || files == NULL) {
    cJSON_Delete(json);
    cJSON_Delete(files);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  for (size_t i = 0; i < list.count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL ||
        cJSON_AddStringToObject(item, "name", list.files[i].name) == NULL ||
        cJSON_AddNumberToObject(item, "size", list.files[i].size) == NULL ||
        !cJSON_AddItemToArray(files, item)) {
      cJSON_Delete(item);
      cJSON_Delete(files);
      cJSON_Delete(json);
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "out of memory");
    }
  }
  cJSON_AddNumberToObject(json, "count", list.count);
  if (cJSON_AddBoolToObject(json, "files_supported", files_supported) == NULL ||
      !cJSON_AddItemToObject(json, "files", files)) {
    cJSON_Delete(files);
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  cJSON *card_info = cJSON_CreateObject();
  if (card_info == NULL) {
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  bool card_info_allocated = true;
  if (!h4_sd_info_available()) {
    card_info_allocated = cJSON_AddStringToObject(card_info, "state", "unsupported") != NULL;
  } else {
    dipstick_sd_info_t info;
    status = dipstick_service_sd_info(&info);
    if (status == DIPSTICK_OK) {
      card_info_allocated =
          cJSON_AddStringToObject(card_info, "state", "available") != NULL &&
          cJSON_AddBoolToObject(card_info, "present", info.present) != NULL &&
          cJSON_AddStringToObject(card_info, "filesystem", info.filesystem) != NULL;
    } else {
      card_info_allocated = cJSON_AddStringToObject(card_info, "state", "unavailable") != NULL;
    }
  }
  if (!card_info_allocated || !cJSON_AddItemToObject(json, "card_info", card_info)) {
    cJSON_Delete(card_info);
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  return send_json(request, json);
}

static esp_err_t sd_read_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;
  if (require_sd_files(request) != ESP_OK)
    return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid JSON body\"}");
  const char *name;
  if (!json_string(body, "name", &name) ||
      !dipstick_service_sd_filename_valid(name)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"valid file name is required\"}");
  }
  char safe_name[DIPSTICK_SD_FILENAME_MAX_LEN + 1];
  size_t name_length = strlen(name);
  memcpy(safe_name, name, name_length + 1);
  cJSON_Delete(body);

  uint8_t *data = malloc(DIPSTICK_SD_FILE_MAX_BYTES);
  if (data == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  size_t length = 0;
  int status = read_sd_file(safe_name, data, &length);
  if (status != DIPSTICK_OK) {
    secure_clear(data, DIPSTICK_SD_FILE_MAX_BYTES);
    free(data);
    return send_sd_service_error(request, status);
  }
  char disposition[96];
  snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"",
           safe_name);
  httpd_resp_set_type(request, "application/octet-stream");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  httpd_resp_set_hdr(request, "Content-Disposition", disposition);
  esp_err_t err = httpd_resp_send(request, (const char *)data, length);
  secure_clear(data, DIPSTICK_SD_FILE_MAX_BYTES);
  free(data);
  return err;
}

static esp_err_t sd_import_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;
  if (require_sd_files(request) != ESP_OK)
    return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid JSON body\"}");
  bool confirm = false;
  if (!json_bool(body, "confirm", &confirm) || !confirm) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"confirm=true is required\"}");
  }
  cJSON_Delete(body);

  uint8_t *data = malloc(DIPSTICK_SD_FILE_MAX_BYTES);
  if (data == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  size_t length = 0;
  int status = read_sd_file("ESP32.INI", data, &length);
  if (status != DIPSTICK_OK) {
    secure_clear(data, DIPSTICK_SD_FILE_MAX_BYTES);
    free(data);
    return send_sd_service_error(request, status);
  }
  dipstick_sd_config_t imported;
  if (!dipstick_sd_config_parse(data, length, &imported)) {
    secure_clear(data, DIPSTICK_SD_FILE_MAX_BYTES);
    free(data);
    secure_clear(&imported, sizeof(imported));
    return send_error(request, "422 Unprocessable Content",
                      "{\"error\":\"ESP32.INI is invalid or contains unsupported settings\"}");
  }
  secure_clear(data, DIPSTICK_SD_FILE_MAX_BYTES);
  free(data);

  uint32_t previous_baud = uart_bridge_baud();
  bool baud_changed = false;
  if (imported.have_uart_baud) {
    esp_err_t err = uart_bridge_set_baud_persistent(imported.uart_baud);
    if (err != ESP_OK) {
      secure_clear(&imported, sizeof(imported));
      return send_error(request, "503 Service Unavailable",
                        "{\"error\":\"could not apply serial baud configuration\"}");
    }
    baud_changed = true;
  }

  bool wifi_imported = false;
  if (imported.have_wifi) {
    esp_err_t err = wifi_manager_connect(imported.ssid, imported.password);
    if (err != ESP_OK) {
      esp_err_t rollback = baud_changed
        ? uart_bridge_set_baud_persistent(previous_baud) : ESP_OK;
      secure_clear(&imported, sizeof(imported));
      if (rollback != ESP_OK)
        return send_error(request, "500 Internal Server Error",
                          "{\"error\":\"Wi-Fi import failed and serial baud rollback failed\"}");
      if (err == ESP_ERR_TIMEOUT)
        return send_error(request, "504 Gateway Timeout",
                          "{\"error\":\"Wi-Fi connection timed out; serial baud was restored\"}");
      if (err == ESP_ERR_INVALID_STATE)
        return send_error(request, "502 Bad Gateway",
                          "{\"error\":\"router rejected the imported credentials; serial baud was restored\"}");
      return send_error(request, "503 Service Unavailable",
                        "{\"error\":\"Wi-Fi import failed; serial baud was restored\"}");
    }
    wifi_imported = true;
  }
  uint32_t imported_baud = imported.uart_baud;
  bool serial_imported = imported.have_uart_baud;
  secure_clear(&imported, sizeof(imported));

  cJSON *result = cJSON_CreateObject();
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(result, "wifi_imported", wifi_imported);
  cJSON_AddBoolToObject(result, "serial_imported", serial_imported);
  if (serial_imported)
    cJSON_AddNumberToObject(result, "uart_baud", imported_baud);
  esp_err_t err = send_json(request, result);
  if (err == ESP_OK && wifi_imported)
    wifi_manager_complete_connect_response();
  return err;
}

#if CONFIG_IDF_TARGET_ESP32C5
static esp_err_t user_led_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  bool enabled = false;
  esp_err_t err;
  if (request->method == HTTP_POST) {
    cJSON *body = NULL;
    if (receive_json(request, &body) != DIPSTICK_OK)
      return send_error(request, "400 Bad Request",
                        "{\"error\":\"invalid JSON body\"}");
    if (!json_bool(body, "enabled", &enabled)) {
      cJSON_Delete(body);
      return send_error(request, "400 Bad Request",
                        "{\"error\":\"enabled must be a boolean\"}");
    }
    cJSON_Delete(body);
    err = xiao_c5_user_led_set(enabled);
  } else {
    err = xiao_c5_user_led_get(&enabled);
  }
  if (err != ESP_OK)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"user LED unavailable\"}");

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(json, "enabled", enabled);
  cJSON_AddNumberToObject(json, "gpio", 27);
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return send_json(request, json);
}
#endif

static esp_err_t stm32_control_action(httpd_req_t *request,
                                      bool enter_bootloader)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  bool confirmed = false;
  if (!json_bool(body, "confirm", &confirmed) || !confirmed) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"confirm=true is required\"}");
  }
  cJSON_Delete(body);

  if (h4_operation_lock == NULL ||
      xSemaphoreTake(h4_operation_lock, 0) != pdTRUE)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"another NanoVNA operation is in progress\"}");
  esp_err_t err = enter_bootloader ? stm32_control_enter_bootloader()
                                   : stm32_control_reset_to_application();
  xSemaphoreGive(h4_operation_lock);
  if (err == ESP_ERR_NOT_SUPPORTED)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"STM32 control GPIOs are not configured\"}");
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"STM32 reset control failed\"}");

  cJSON *result = cJSON_CreateObject();
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(result, "ok", true);
  cJSON_AddStringToObject(result, "boot_mode",
                          enter_bootloader ? "system_memory" : "flash");
  cJSON_AddBoolToObject(result, "firmware_transfer_supported",
                        stm32_control_available());
  return send_json(request, result);
}

static esp_err_t stm32_bootloader_handler(httpd_req_t *request)
{
  return stm32_control_action(request, true);
}

static esp_err_t stm32_reset_handler(httpd_req_t *request)
{
  return stm32_control_action(request, false);
}

static bool supported_uart_baud(uint32_t baud)
{
  static const uint32_t rates[] = {9600, 19200, 38400, 57600, 115200};
  for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
    if (rates[i] == baud)
      return true;
  }
  return false;
}

static esp_err_t uart_baud_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  uint32_t baud;
  bool valid = json_u32(cJSON_GetObjectItemCaseSensitive(body, "baud"), &baud);
  bool persist = false;
  cJSON *persist_item = cJSON_GetObjectItemCaseSensitive(body, "persist");
  if (persist_item != NULL && !json_bool(body, "persist", &persist))
    valid = false;
  cJSON_Delete(body);
  if (!valid || !supported_uart_baud(baud))
    return send_error(request, "400 Bad Request", "{\"error\":\"unsupported UART baud rate\"}");
  if (h4_operation_lock == NULL ||
      xSemaphoreTake(h4_operation_lock, 0) != pdTRUE)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"another NanoVNA operation is in progress\"}");

  esp_err_t err = persist ? uart_bridge_set_baud_persistent(baud)
                          : uart_bridge_set_baud(baud);
  xSemaphoreGive(h4_operation_lock);
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not change UART baud rate\"}");

  cJSON *result = cJSON_CreateObject();
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(result, "ok", true);
  cJSON_AddNumberToObject(result, "uart_baud", uart_bridge_baud());
  cJSON_AddBoolToObject(result, "persistent", persist);
  return send_json(request, result);
}

static esp_err_t receive_stm32_image(void *context, uint8_t *buffer,
                                     size_t length)
{
  stm32_update_request_t *work = context;
  if (work == NULL || buffer == NULL || length > work->remaining)
    return ESP_ERR_INVALID_SIZE;

  size_t received = 0;
  while (received < length) {
    int count = httpd_req_recv(work->request, (char *)buffer + received,
                               length - received);
    if (count <= 0)
      return ESP_FAIL;
    received += (size_t)count;
    work->remaining -= (size_t)count;
  }
  return ESP_OK;
}

static bool drain_stm32_image(stm32_update_request_t *work)
{
  uint8_t buffer[512];
  while (work->remaining > 0) {
    size_t chunk = work->remaining < sizeof(buffer)
                     ? work->remaining : sizeof(buffer);
    int count = httpd_req_recv(work->request, (char *)buffer, chunk);
    if (count <= 0)
      return false;
    work->remaining -= (size_t)count;
  }
  return true;
}

static esp_err_t receive_stm32_request_bytes(httpd_req_t *request,
                                             uint8_t *buffer, size_t length)
{
  size_t received = 0;
  while (received < length) {
    int count = httpd_req_recv(request, (char *)buffer + received,
                               length - received);
    if (count <= 0)
      return ESP_FAIL;
    received += (size_t)count;
  }
  return ESP_OK;
}

static uint32_t read_stm32_le32(const uint8_t *bytes)
{
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static esp_err_t read_stm32_segment_header(httpd_req_t *request,
                                           stm32_update_request_t *work)
{
  uint8_t header[STM32_UPLOAD_FIXED_HEADER_SIZE];
  esp_err_t err = receive_stm32_request_bytes(request, header, sizeof(header));
  if (err != ESP_OK)
    return err;
  if (memcmp(header, "H4FW", 4) != 0 || header[4] != 1 ||
      header[5] == 0 || header[5] > STM32_BOOTLOADER_MAX_SEGMENTS ||
      header[6] != 0 || header[7] != 0)
    return ESP_ERR_INVALID_SIZE;

  work->segment_count = header[5];
  uint8_t entries[STM32_BOOTLOADER_MAX_SEGMENTS *
                  STM32_UPLOAD_SEGMENT_ENTRY_SIZE];
  size_t entries_size = work->segment_count *
                        STM32_UPLOAD_SEGMENT_ENTRY_SIZE;
  err = receive_stm32_request_bytes(request, entries, entries_size);
  if (err != ESP_OK)
    return err;

  for (size_t i = 0; i < work->segment_count; i++) {
    const uint8_t *entry = entries + i * STM32_UPLOAD_SEGMENT_ENTRY_SIZE;
    work->segments[i].address = read_stm32_le32(entry);
    work->segments[i].size = read_stm32_le32(entry + 4);
    if (work->segments[i].size == 0 ||
        work->segments[i].size > STM32_BOOTLOADER_MAX_IMAGE_SIZE -
                                   work->image_size)
      return ESP_ERR_INVALID_SIZE;
    work->image_size += work->segments[i].size;
  }

  size_t header_size = sizeof(header) + entries_size;
  if (work->image_size < 8 ||
      request->content_len != header_size + work->image_size)
    return ESP_ERR_INVALID_SIZE;
  work->remaining = work->image_size;
  return ESP_OK;
}

static esp_err_t send_stm32_update_error(httpd_req_t *request, esp_err_t error)
{
  if (error == ESP_ERR_INVALID_SIZE)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid STM32 firmware image or size\"}");
  if (error == ESP_ERR_NOT_SUPPORTED)
    return send_error(request, "422 Unprocessable Entity",
                      "{\"error\":\"unsupported STM32 device or bootloader\"}");
  if (error == ESP_ERR_TIMEOUT)
    return send_error(request, "504 Gateway Timeout",
                      "{\"error\":\"STM32 bootloader UART timeout\"}");
  return send_error(request, "502 Bad Gateway",
                    "{\"error\":\"STM32 firmware transfer or verification failed\"}");
}

static void stm32_update_task(void *context)
{
  stm32_update_request_t *work = context;
  uint32_t baud = uart_bridge_baud();
  bool erase_started = false;
  bool uart_lease = false;
  ESP_LOGI(TAG, "Starting STM32 firmware update: %u bytes in %u segment(s)",
           (unsigned)work->image_size, (unsigned)work->segment_count);
  esp_err_t err = uart_bridge_bootloader_acquire();
  if (err == ESP_OK) {
    uart_lease = true;
    err = stm32_control_enter_bootloader();
  }
  if (err == ESP_OK)
    err = uart_bridge_bootloader_begin();
  if (err == ESP_OK)
    err = stm32_bootloader_program(work->segments, work->segment_count,
                                   receive_stm32_image, work, &erase_started);
  if (err == ESP_OK && work->remaining != 0)
    err = ESP_FAIL;

  if (uart_lease && (err == ESP_OK || !erase_started)) {
    esp_err_t reset_err = stm32_control_reset_to_application();
    if (err == ESP_OK && reset_err != ESP_OK)
      err = reset_err;
  }
  if (uart_lease) {
    esp_err_t restore_err = uart_bridge_bootloader_end(baud);
    if (err == ESP_OK && restore_err != ESP_OK)
      err = restore_err;
  }

  if (err == ESP_OK) {
    ESP_LOGI(TAG, "STM32 firmware update completed and verified (%u bytes)",
             (unsigned)work->image_size);
  } else {
    ESP_LOGE(TAG, "STM32 firmware update failed: %s", esp_err_to_name(err));
  }

  bool body_drained = drain_stm32_image(work);
  if (!body_drained)
    httpd_resp_set_hdr(work->request, "Connection", "close");

  if (err == ESP_OK) {
    cJSON *result = cJSON_CreateObject();
    if (result != NULL) {
      cJSON_AddBoolToObject(result, "ok", true);
      cJSON_AddBoolToObject(result, "verified", true);
      cJSON_AddNumberToObject(result, "bytes", (double)work->image_size);
      send_json(work->request, result);
    } else {
      httpd_resp_send_err(work->request, HTTPD_500_INTERNAL_SERVER_ERROR,
                          "out of memory");
    }
  } else {
    send_stm32_update_error(work->request, err);
  }

  xSemaphoreGive(h4_operation_lock);
  httpd_req_async_handler_complete(work->request);
  free(work);
  vTaskDelete(NULL);
}

static esp_err_t stm32_firmware_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) {
    ESP_LOGW(TAG, "STM32 firmware update request rejected: unauthorized");
    return ESP_OK;
  }
  if (!stm32_control_available())
    return send_stm32_request_error(request, "503 Service Unavailable",
                                    "{\"error\":\"STM32 BOOT0 and NRST controls are not configured\"}");
  char confirmation[8];
  if (httpd_req_get_hdr_value_str(request, "X-Confirm-STM32-Update",
                                  confirmation, sizeof(confirmation)) != ESP_OK ||
      strcmp(confirmation, "true") != 0)
    return send_stm32_request_error(request, "400 Bad Request",
                                    "{\"error\":\"X-Confirm-STM32-Update: true is required\"}");

  size_t format_length = httpd_req_get_hdr_value_len(
    request, "X-STM32-Image-Format");
  bool sparse_image = false;
  if (format_length > 0) {
    char format[16];
    if (format_length >= sizeof(format) ||
        httpd_req_get_hdr_value_str(request, "X-STM32-Image-Format", format,
                                    sizeof(format)) != ESP_OK ||
        strcmp(format, "sparse-v1") != 0)
      return send_stm32_request_error(request, "400 Bad Request",
                                      "{\"error\":\"unsupported STM32 image format\"}");
    sparse_image = true;
  }
  if (request->content_len > (sparse_image ? STM32_UPLOAD_MAX_BODY_SIZE
                                           : STM32_BOOTLOADER_MAX_IMAGE_SIZE))
    return send_stm32_request_error(request, "413 Payload Too Large",
                                    "{\"error\":\"STM32 firmware exceeds the 248 KiB payload limit\"}");
  if (request->content_len < (sparse_image
                                ? STM32_UPLOAD_FIXED_HEADER_SIZE +
                                    STM32_UPLOAD_SEGMENT_ENTRY_SIZE + 8
                                : 8))
    return send_stm32_request_error(request, "400 Bad Request",
                                    "{\"error\":\"STM32 firmware image is too small\"}");
  if (h4_operation_lock == NULL ||
      xSemaphoreTake(h4_operation_lock, 0) != pdTRUE)
    return send_stm32_request_error(request, "503 Service Unavailable",
                                    "{\"error\":\"another NanoVNA operation is in progress\"}");

  stm32_update_request_t *work = calloc(1, sizeof(*work));
  if (work == NULL) {
    xSemaphoreGive(h4_operation_lock);
    return send_stm32_request_error(request, "503 Service Unavailable",
                                    "{\"error\":\"not enough memory for STM32 update\"}");
  }
  esp_err_t err;
  if (sparse_image) {
    err = read_stm32_segment_header(request, work);
  } else {
    work->image_size = request->content_len;
    work->remaining = request->content_len;
    work->segment_count = 1;
    work->segments[0].address = 0x08000000U;
    work->segments[0].size = request->content_len;
    err = ESP_OK;
  }
  if (err != ESP_OK) {
    free(work);
    xSemaphoreGive(h4_operation_lock);
    return send_stm32_request_error(request, "400 Bad Request",
                                    "{\"error\":\"invalid STM32 firmware segment map\"}");
  }
  err = httpd_req_async_handler_begin(request, &work->request);
  if (err != ESP_OK) {
    free(work);
    xSemaphoreGive(h4_operation_lock);
    return send_stm32_request_error(request, "503 Service Unavailable",
                                    "{\"error\":\"could not queue STM32 firmware update\"}");
  }
  if (xTaskCreate(stm32_update_task, "stm32_update",
                  STM32_UPDATE_TASK_STACK_SIZE, work,
                  tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
    httpd_resp_set_hdr(work->request, "Connection", "close");
    send_error(work->request, "503 Service Unavailable",
               "{\"error\":\"could not start STM32 firmware update\"}");
    httpd_req_async_handler_complete(work->request);
    free(work);
    xSemaphoreGive(h4_operation_lock);
  }
  return ESP_OK;
}

static bool json_string(const cJSON *object, const char *name, const char **value)
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (!cJSON_IsString(item) || item->valuestring == NULL)
    return false;
  *value = item->valuestring;
  return true;
}

static esp_err_t auth_login_handler(httpd_req_t *request)
{
  add_ota_cors_headers(request);
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");

  const char *username, *password;
  if (!json_string(body, "username", &username) ||
      !json_string(body, "password", &password)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"username and password are required\"}");
  }

  char token[DIPSTICK_AUTH_TOKEN_LENGTH + 1];
  bool authenticated = dipstick_auth_login(username, password, token,
                                           sizeof(token));
  cJSON_Delete(body);
  if (!authenticated)
    return send_error(request, "401 Unauthorized", "{\"error\":\"invalid login or password\"}");

  cJSON *result = cJSON_CreateObject();
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddStringToObject(result, "token", token);
  cJSON_AddBoolToObject(result, "credentials_default",
                        dipstick_auth_credentials_default());
  return send_json(request, result);
}

static esp_err_t auth_logout_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  esp_err_t err = dipstick_auth_logout();
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not end login session\"}");

  cJSON *result = cJSON_CreateObject();
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(result, "ok", true);
  return send_json(request, result);
}

static esp_err_t auth_credentials_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");

  const char *username, *password;
  if (!json_string(body, "username", &username) ||
      !json_string(body, "password", &password)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"username and password are required\"}");
  }

  char token[DIPSTICK_AUTH_TOKEN_LENGTH + 1];
  esp_err_t err = dipstick_auth_change_credentials(username, password, token,
                                                   sizeof(token));
  cJSON_Delete(body);
  if (err == ESP_ERR_INVALID_ARG)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"login must be 1-32 letters, digits, dot, underscore or hyphen; password must be 8-63 printable ASCII characters\"}");
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not save login credentials\"}");

  cJSON *result = cJSON_CreateObject();
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddStringToObject(result, "token", token);
  cJSON_AddBoolToObject(result, "credentials_default", false);
  return send_json(request, result);
}

static const char *wifi_state_name(wifi_manager_state_t state)
{
  switch (state) {
    case WIFI_MANAGER_STATE_CONNECTING: return "connecting";
    case WIFI_MANAGER_STATE_CONNECTED: return "connected";
    case WIFI_MANAGER_STATE_DISCONNECTED: return "disconnected";
    case WIFI_MANAGER_STATE_AP:
    default: return "ap";
  }
}

static void add_wifi_status(cJSON *json, const wifi_manager_status_t *status)
{
  cJSON_AddStringToObject(json, "state", wifi_state_name(status->state));
  cJSON_AddBoolToObject(json, "connected",
                        status->state == WIFI_MANAGER_STATE_CONNECTED);
  cJSON_AddBoolToObject(json, "configured", status->configured);
  cJSON_AddStringToObject(json, "ssid", status->ssid);
  cJSON_AddStringToObject(json, "ip", status->ip);
  cJSON_AddStringToObject(json, "hostname", WIFI_MANAGER_HOSTNAME);
}

static esp_err_t wifi_status_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  wifi_manager_status_t status;
  wifi_manager_get_status(&status);
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  add_wifi_status(json, &status);
  return send_json(request, json);
}

static esp_err_t serial_settings_get_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  serial_console_settings_t settings;
  esp_err_t err = serial_console_settings_get(&settings);
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not load serial settings\"}");

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(json, "usb_enabled", settings.usb_enabled);
  cJSON_AddBoolToObject(json, "tcp_enabled", settings.tcp_enabled);
  cJSON_AddNumberToObject(json, "tcp_port", settings.tcp_port);
  cJSON_AddBoolToObject(json, "tcp_auth_required",
                        settings.tcp_auth_required);
  return send_json(request, json);
}

static esp_err_t serial_settings_post_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid JSON body\"}");

  serial_console_settings_t settings;
  uint32_t tcp_port;
  bool valid = json_bool(body, "usb_enabled", &settings.usb_enabled) &&
               json_bool(body, "tcp_enabled", &settings.tcp_enabled) &&
               json_u32(cJSON_GetObjectItemCaseSensitive(body, "tcp_port"),
                        &tcp_port) &&
               tcp_port <= UINT16_MAX &&
               json_bool(body, "tcp_auth_required",
                         &settings.tcp_auth_required);
  cJSON_Delete(body);
  if (!valid || tcp_port < SERIAL_CONSOLE_TCP_PORT_MIN ||
      tcp_port > SERIAL_CONSOLE_TCP_PORT_MAX)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid serial settings or TCP port\"}");

  settings.tcp_port = tcp_port;
  esp_err_t err = serial_console_settings_set(&settings);
  if (err == ESP_ERR_INVALID_ARG)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"TCP port must be between 1024 and 65535\"}");
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not save serial settings\"}");

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(json, "ok", true);
  return send_json(request, json);
}

static esp_err_t mcp_settings_get_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  mcp_settings_t settings;
  if (mcp_settings_get(&settings) != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not load MCP settings\"}");
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(json, "enabled", settings.enabled);
  cJSON_AddBoolToObject(json, "key_configured", settings.key_configured);
  cJSON_AddStringToObject(json, "endpoint", "/mcp");
  cJSON_AddStringToObject(json, "allowed_origins", settings.allowed_origins);
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return send_json(request, json);
}

static esp_err_t mcp_settings_post_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid JSON body\"}");
  mcp_settings_t settings;
  const char *allowed_origins;
  bool valid = json_bool(body, "enabled", &settings.enabled) &&
               json_string(body, "allowed_origins", &allowed_origins) &&
               strlen(allowed_origins) <= MCP_SETTINGS_ALLOWED_ORIGINS_MAX;
  if (valid)
    strlcpy(settings.allowed_origins, allowed_origins,
            sizeof(settings.allowed_origins));
  settings.key_configured = false;
  cJSON_Delete(body);
  if (!valid || !mcp_settings_valid(&settings))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid MCP settings or Origin list\"}");
  int err = mcp_settings_set(&settings);
  if (err == ESP_ERR_INVALID_ARG)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid MCP settings or Origin list\"}");
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not save MCP settings\"}");
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddBoolToObject(json, "ok", true);
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return send_json(request, json);
}

static esp_err_t mcp_key_rotate_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;
  if (request->content_len != 0)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"key rotation does not accept a request body\"}");

  char one_time_key[MCP_SETTINGS_BEARER_KEY_LENGTH + 1U];
  int err = mcp_settings_rotate_key(one_time_key, sizeof(one_time_key));
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not rotate MCP key\"}");
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) {
    memset(one_time_key, 0, sizeof(one_time_key));
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  cJSON_AddStringToObject(json, "bearer_key", one_time_key);
  memset(one_time_key, 0, sizeof(one_time_key));
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return send_json(request, json);
}

static bool parse_serial_console_cursor(const char *text, uint64_t *cursor)
{
  if (text == NULL || cursor == NULL || text[0] == '\0')
    return false;
  uint64_t value = 0;
  for (const char *current = text; *current != '\0'; current++) {
    if (*current < '0' || *current > '9')
      return false;
    uint8_t digit = (uint8_t)(*current - '0');
    if (value > (UINT64_MAX - digit) / 10)
      return false;
    value = value * 10 + digit;
  }
  *cursor = value;
  return true;
}

static esp_err_t serial_console_read_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  uint64_t after = 0;
  size_t query_length = httpd_req_get_url_query_len(request);
  if (query_length > 0) {
    char query[64];
    char value[24];
    if (query_length >= sizeof(query) ||
        httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "after", value, sizeof(value)) != ESP_OK ||
        !parse_serial_console_cursor(value, &after))
      return send_error(request, "400 Bad Request",
                        "{\"error\":\"invalid serial console cursor\"}");
  }

  uint8_t output[SERIAL_CONSOLE_READ_SIZE];
  size_t output_length = 0;
  uint64_t next_cursor = after;
  esp_err_t err = uart_bridge_console_read(after, output, sizeof(output),
                                           &output_length, &next_cursor);
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not read serial console buffer\"}");

  char text[SERIAL_CONSOLE_READ_SIZE + 1];
  for (size_t i = 0; i < output_length; i++) {
    uint8_t ch = output[i];
    text[i] = ch == '\r' || ch == '\n' || ch == '\t' ||
                      (ch >= 0x20 && ch <= 0x7e)
                ? (char)ch : '.';
  }
  text[output_length] = '\0';

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  cJSON_AddNumberToObject(json, "cursor", (double)next_cursor);
  cJSON_AddStringToObject(json, "data", text);
  return send_json(request, json);
}

static esp_err_t wifi_scan_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  wifi_manager_network_t networks[WIFI_MANAGER_SCAN_MAX_RESULTS];
  size_t count = 0;
  esp_err_t err = wifi_manager_scan(networks,
                                    WIFI_MANAGER_SCAN_MAX_RESULTS, &count);
  if (err == ESP_ERR_INVALID_STATE)
    return send_error(request, "409 Conflict",
                      "{\"error\":\"network scanning is available only while the setup access point is active\"}");
  if (err == ESP_ERR_TIMEOUT)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"Wi-Fi is busy; try scanning again\"}");
  if (err == ESP_ERR_NO_MEM)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"not enough memory to scan networks\"}");
  if (err != ESP_OK)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"Wi-Fi network scan failed\"}");

  cJSON *json = cJSON_CreateObject();
  cJSON *network_list = cJSON_CreateArray();
  if (json == NULL || network_list == NULL) {
    cJSON_Delete(json);
    cJSON_Delete(network_list);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }

  for (size_t i = 0; i < count; i++) {
    cJSON *network = cJSON_CreateObject();
    if (network == NULL ||
        cJSON_AddStringToObject(network, "ssid", networks[i].ssid) == NULL ||
        cJSON_AddNumberToObject(network, "rssi", networks[i].rssi) == NULL ||
        cJSON_AddStringToObject(network, "security", networks[i].security) == NULL ||
        !cJSON_AddItemToArray(network_list, network)) {
      cJSON_Delete(network);
      cJSON_Delete(network_list);
      cJSON_Delete(json);
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "out of memory");
    }
  }

  cJSON_AddNumberToObject(json, "count", count);
  if (!cJSON_AddItemToObject(json, "networks", network_list)) {
    cJSON_Delete(network_list);
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  return send_json(request, json);
}

static esp_err_t wifi_connect_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");

  const char *ssid, *password;
  if (!json_string(body, "ssid", &ssid) ||
      !json_string(body, "password", &password)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"ssid and password are required\"}");
  }

  esp_err_t err = wifi_manager_connect(ssid, password);
  cJSON_Delete(body);
  if (err == ESP_ERR_INVALID_ARG)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"SSID or password is outside supported limits\"}");
  if (err == ESP_ERR_TIMEOUT)
    return send_error(request, "504 Gateway Timeout",
                      "{\"error\":\"No DHCP address before timeout; check router signal, DHCP and network band compatibility\"}");
  if (err == ESP_ERR_INVALID_STATE)
    return send_error(request, "502 Bad Gateway",
                      "{\"error\":\"Router rejected the connection; check the password, signal and Wi-Fi security compatibility\"}");
  if (err != ESP_OK)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"Wi-Fi connection could not be completed\"}");

  wifi_manager_status_t status;
  wifi_manager_get_status(&status);
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  add_wifi_status(json, &status);
  cJSON_AddStringToObject(json, "url", "http://dipstick.local/");
  err = send_json(request, json);
  if (err == ESP_OK)
    wifi_manager_complete_connect_response();
  return err;
}

static esp_err_t wifi_forget_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;

  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  bool confirm = false;
  if (!json_bool(body, "confirm", &confirm) || !confirm) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"confirm=true is required\"}");
  }
  cJSON_Delete(body);

  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");

  esp_err_t err = wifi_manager_forget();
  if (err != ESP_OK) {
    cJSON_Delete(json);
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"could not forget Wi-Fi configuration\"}");
  }
  cJSON_AddBoolToObject(json, "ok", true);
  cJSON_AddStringToObject(json, "next", "access_point");
  err = send_json(request, json);
  wifi_manager_complete_forget_response();
  return err;
}

static bool add_swr(cJSON *object, const char *name, uint16_t swr100)
{
  if (swr100 == UINT16_MAX)
    return cJSON_AddNullToObject(object, name) != NULL;
  return cJSON_AddNumberToObject(object, name, swr100 / 100.0) != NULL;
}

static bool add_scaled(cJSON *object, const char *name, int32_t value, double scale)
{
  if (value == INT32_MIN + 1)
    return cJSON_AddNullToObject(object, name) != NULL;
  return cJSON_AddNumberToObject(object, name, value / scale) != NULL;
}

static bool add_integer(cJSON *object, const char *name, int32_t value)
{
  if (value == INT32_MIN + 1)
    return cJSON_AddNullToObject(object, name) != NULL;
  return cJSON_AddNumberToObject(object, name, value) != NULL;
}

static void add_calibration(cJSON *object, const dipstick_calibration_t *calibration)
{
  cJSON_AddNumberToObject(object, "flags", calibration->flags);
  cJSON_AddNumberToObject(object, "range", calibration->range);
  cJSON_AddNumberToObject(object, "step", calibration->step);
  cJSON_AddNumberToObject(object, "warning", calibration->warning);
  cJSON_AddBoolToObject(object, "complete", calibration->complete != 0);
  cJSON_AddBoolToObject(object, "active", calibration->active != 0);
  cJSON_AddNumberToObject(object, "start_hz", calibration->start_hz);
  cJSON_AddNumberToObject(object, "stop_hz", calibration->stop_hz);
}

static bool add_scan(cJSON *object, const dipstick_scan_result_t *scan,
                     bool include_points)
{
  if (cJSON_AddNumberToObject(object, "flags", scan->flags) == NULL ||
      cJSON_AddNumberToObject(object, "calibration_slot", scan->calibration_slot) == NULL ||
      cJSON_AddNumberToObject(object, "calibration_state", scan->calibration_state) == NULL ||
      cJSON_AddNumberToObject(object, "start_hz", scan->start_hz) == NULL ||
      cJSON_AddNumberToObject(object, "stop_hz", scan->stop_hz) == NULL)
    return false;
  cJSON *analysis = cJSON_CreateObject();
  if (analysis == NULL) return false;
  if (cJSON_AddNumberToObject(analysis, "flags", scan->analysis.flags) == NULL) goto analysis_error;
  if (!add_swr(analysis, "swr", scan->analysis.swr100)) goto analysis_error;
  if (cJSON_AddNumberToObject(analysis, "dip_hz", scan->analysis.dip_hz) == NULL ||
      cJSON_AddNumberToObject(analysis, "bandwidth_2to1_low_hz", scan->analysis.bandwidth_low_hz) == NULL ||
      cJSON_AddNumberToObject(analysis, "bandwidth_2to1_high_hz", scan->analysis.bandwidth_high_hz) == NULL)
    goto analysis_error;
  if (!add_scaled(analysis, "resistance_ohms", scan->analysis.resistance_tenths, 10.0) ||
      !add_scaled(analysis, "reactance_ohms", scan->analysis.reactance_tenths, 10.0))
    goto analysis_error;
  if (!cJSON_AddItemToObject(object, "analysis", analysis)) goto analysis_error;
  if (!include_points) return true;
  cJSON *points = cJSON_CreateArray();
  if (points == NULL) return false;
  for (size_t i = 0; i < scan->point_count; i++) {
    const dipstick_sample_t *sample = &scan->points[i];
    cJSON *point = cJSON_CreateObject();
    if (point == NULL) { cJSON_Delete(points); return false; }
    if (cJSON_AddNumberToObject(point, "index", sample->index) == NULL ||
        cJSON_AddNumberToObject(point, "frequency_hz", sample->frequency_hz) == NULL) {
      cJSON_Delete(point); cJSON_Delete(points); return false;
    }
    if (!add_swr(point, "swr", sample->swr100) ||
        !add_scaled(point, "gamma_re", sample->gamma_re_10000, 10000.0) ||
        !add_scaled(point, "gamma_im", sample->gamma_im_10000, 10000.0) ||
        !add_scaled(point, "resistance_ohms", sample->resistance_tenths, 10.0) ||
        !add_scaled(point, "reactance_ohms", sample->reactance_tenths, 10.0)) {
      cJSON_Delete(point); cJSON_Delete(points); return false;
    }
    if (!cJSON_AddItemToArray(points, point)) {
      cJSON_Delete(point); cJSON_Delete(points); return false;
    }
  }
  if (!cJSON_AddItemToObject(object, "points", points)) {
    cJSON_Delete(points);
    return false;
  }
  return true;

analysis_error:
  cJSON_Delete(analysis);
  return false;
}

static bool json_sweep_range(cJSON *body, uint32_t *start_hz,
                             uint32_t *stop_hz, uint16_t *points)
{
  uint32_t count;
  if (body == NULL || start_hz == NULL || stop_hz == NULL || points == NULL ||
      !json_u32(cJSON_GetObjectItemCaseSensitive(body, "start_hz"), start_hz) ||
      !json_u32(cJSON_GetObjectItemCaseSensitive(body, "stop_hz"), stop_hz) ||
      !json_u32(cJSON_GetObjectItemCaseSensitive(body, "points"), &count) ||
      count > UINT16_MAX || *start_hz < 50000 || *stop_hz <= *start_hz ||
      *stop_hz > 3000000000U || count < 2 ||
      count > DIPSTICK_MAX_SCAN_POINTS)
    return false;
  *points = (uint16_t)count;
  return true;
}

static bool add_measurement_points(cJSON *json, const char *property,
                                   const char *value_name,
                                   const dipstick_chart_point_t *values,
                                   size_t count)
{
  cJSON *points = cJSON_CreateArray();
  if (points == NULL)
    return false;
  for (size_t i = 0; i < count; i++) {
    cJSON *point = cJSON_CreateObject();
    if (point == NULL ||
        cJSON_AddNumberToObject(point, "index", values[i].index) == NULL ||
        cJSON_AddNumberToObject(point, "frequency_hz",
                                values[i].frequency_hz) == NULL ||
        !add_scaled(point, value_name, values[i].value_hundredths, 100.0) ||
        !cJSON_AddItemToArray(points, point)) {
      cJSON_Delete(point);
      cJSON_Delete(points);
      return false;
    }
  }
  if (!cJSON_AddItemToObject(json, property, points)) {
    cJSON_Delete(points);
    return false;
  }
  return true;
}

static esp_err_t capabilities_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;

  char query[32], refresh_text[8];
  bool force_refresh = httpd_req_get_url_query_str(request, query,
                                                   sizeof(query)) == ESP_OK &&
                       httpd_query_key_value(query, "refresh", refresh_text,
                                             sizeof(refresh_text)) == ESP_OK &&
                       strcmp(refresh_text, "1") == 0;
  bool needs_refresh = false;
  if (capabilities_lock != NULL &&
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
    needs_refresh = capabilities_state == CAPABILITIES_EMPTY;
    xSemaphoreGive(capabilities_lock);
  }
  if (needs_refresh || force_refresh)
    schedule_capabilities_refresh(force_refresh);

  capabilities_state_t state = CAPABILITIES_EMPTY;
  int error = DIPSTICK_ERR_TRANSPORT;
  bool loaded = false;
  dipstick_capabilities_t *caps = malloc(sizeof(*caps));
  if (caps == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  if (capabilities_lock != NULL &&
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
    state = capabilities_state;
    error = capabilities_error;
    loaded = startup_capabilities_loaded;
    if (state == CAPABILITIES_READY && loaded)
      *caps = startup_capabilities;
    xSemaphoreGive(capabilities_lock);
  }
  if (state != CAPABILITIES_READY || !loaded) {
    cJSON *pending = cJSON_CreateObject();
    free(caps);
    if (pending == NULL)
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "out of memory");
    if (state == CAPABILITIES_LOADING) {
      cJSON_AddStringToObject(pending, "state", "loading");
    } else {
      cJSON_AddStringToObject(pending, "state", "unavailable");
      cJSON_AddStringToObject(pending, "error", capabilities_error_message(error));
      cJSON_AddStringToObject(pending, "diagnostic", capabilities_diagnostic());
    }
    return send_json(request, pending);
  }

  cJSON *json = cJSON_CreateObject();
  cJSON *bands = cJSON_CreateArray(), *modes = cJSON_CreateArray(), *regions = cJSON_CreateArray();
  cJSON *features = cJSON_CreateObject(), *advanced = cJSON_CreateArray();
  if (json == NULL || bands == NULL || modes == NULL || regions == NULL ||
      features == NULL || advanced == NULL) {
    cJSON_Delete(json); cJSON_Delete(bands); cJSON_Delete(modes); cJSON_Delete(regions);
    cJSON_Delete(features); cJSON_Delete(advanced); free(caps);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  }
  cJSON_AddStringToObject(json, "state", "ready");
  cJSON_AddStringToObject(json, "protocol", "DTAPI/1");
  cJSON_AddStringToObject(json, "name", caps->name);
  cJSON *selected = cJSON_CreateObject(), *calibration = cJSON_CreateObject();
  if (selected == NULL || calibration == NULL) {
    cJSON_Delete(selected); cJSON_Delete(calibration); cJSON_Delete(json);
    cJSON_Delete(bands); cJSON_Delete(modes); cJSON_Delete(regions);
    cJSON_Delete(features); cJSON_Delete(advanced); free(caps);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  }
  cJSON_AddNumberToObject(selected, "band_id", caps->band_id);
  cJSON_AddNumberToObject(selected, "region_id", caps->region_id);
  cJSON_AddNumberToObject(selected, "mode_id", caps->mode_id);
  cJSON_AddNumberToObject(selected, "target_hz", caps->target_hz);
  cJSON_AddNumberToObject(calibration, "state", caps->calibration_state);
  cJSON_AddNumberToObject(calibration, "flags", caps->calibration_flags);
  cJSON_AddNumberToObject(calibration, "start_hz", caps->calibration_start_hz);
  cJSON_AddNumberToObject(calibration, "stop_hz", caps->calibration_stop_hz);
  cJSON_AddItemToObject(json, "selected", selected);
  cJSON_AddItemToObject(json, "calibration", calibration);
  for (size_t i = 0; i < caps->band_count; i++) {
    const dipstick_band_t *band = &caps->bands[i];
    cJSON *item = cJSON_CreateObject();
    if (item == NULL) continue;
    cJSON_AddNumberToObject(item, "id", band->id);
    cJSON_AddStringToObject(item, "name", band->name);
    cJSON_AddNumberToObject(item, "low_hz", band->low_hz);
    cJSON_AddNumberToObject(item, "high_hz", band->high_hz);
    cJSON_AddNumberToObject(item, "calibration_slot", band->calibration_slot);
    cJSON_AddItemToArray(bands, item);
  }
  for (size_t i = 0; i < caps->mode_count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL) continue;
    cJSON_AddNumberToObject(item, "id", caps->modes[i].id);
    cJSON_AddStringToObject(item, "name", caps->modes[i].name);
    cJSON_AddItemToArray(modes, item);
  }
  for (size_t i = 0; i < caps->region_count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL) continue;
    cJSON_AddNumberToObject(item, "id", caps->regions[i].id);
    cJSON_AddStringToObject(item, "name", caps->regions[i].name);
    cJSON_AddItemToArray(regions, item);
  }
  cJSON_AddItemToObject(json, "bands", bands);
  cJSON_AddItemToObject(json, "modes", modes);
  cJSON_AddItemToObject(json, "regions", regions);
  for (size_t i = 0; i < caps->advanced_count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL) continue;
    cJSON_AddStringToObject(item, "id", caps->advanced[i].id);
    cJSON_AddStringToObject(item, "name", caps->advanced[i].name);
    cJSON_AddItemToArray(advanced, item);
  }
  cJSON_AddItemToObject(json, "advanced", advanced);
  cJSON_AddBoolToObject(features, "scan", (caps->features & DIPSTICK_FEATURE_SCAN) != 0);
  cJSON_AddBoolToObject(features, "tune", (caps->features & DIPSTICK_FEATURE_TUNE) != 0);
  cJSON_AddBoolToObject(features, "calibration", (caps->features & DIPSTICK_FEATURE_CALIBRATION) != 0);
  cJSON_AddBoolToObject(features, "cable", (caps->features & DIPSTICK_FEATURE_CABLE) != 0);
  cJSON_AddBoolToObject(features, "coax", (caps->features & DIPSTICK_FEATURE_COAX) != 0);
  cJSON_AddBoolToObject(features, "results", (caps->features & DIPSTICK_FEATURE_RESULTS) != 0);
  cJSON_AddBoolToObject(features, "config", (caps->features & DIPSTICK_FEATURE_CONFIG) != 0);
  cJSON_AddBoolToObject(features, "chart", (caps->features & DIPSTICK_FEATURE_CHART) != 0);
  cJSON_AddBoolToObject(features, "advanced", (caps->features & DIPSTICK_FEATURE_ADVANCED) != 0);
  cJSON_AddBoolToObject(features, "loss", (caps->features & DIPSTICK_FEATURE_LOSS) != 0);
  cJSON_AddBoolToObject(features, "filter", (caps->features & DIPSTICK_FEATURE_FILTER) != 0);
  cJSON_AddBoolToObject(features, "choke", (caps->features & DIPSTICK_FEATURE_CHOKE) != 0);
  cJSON_AddBoolToObject(features, "sd_files", (caps->features & DIPSTICK_FEATURE_SD_FILES) != 0);
  cJSON_AddBoolToObject(features, "sd_info", (caps->features & DIPSTICK_FEATURE_SD_INFO) != 0);
  cJSON_AddItemToObject(json, "features", features);
  free(caps);
  return send_json(request, json);
}

static esp_err_t scan_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  int result = receive_json(request, &body);
  if (result != DIPSTICK_OK) return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  uint32_t region, mode, points = 201, value;
  if (!json_u32(cJSON_GetObjectItemCaseSensitive(body, "region_id"), &region) || region < 1 || region > 3 ||
      !json_u32(cJSON_GetObjectItemCaseSensitive(body, "mode_id"), &mode) || mode >= DIPSTICK_MAX_MODES) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid region or mode\"}");
  }
  cJSON *points_item = cJSON_GetObjectItemCaseSensitive(body, "points");
  if (points_item != NULL && (!json_u32(points_item, &points) || points < 2 || points > DIPSTICK_MAX_SCAN_POINTS)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"points must be between 2 and 201\"}");
  }
  cJSON *bands = cJSON_GetObjectItemCaseSensitive(body, "band_ids");
  if (bands != NULL && !cJSON_IsArray(bands)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"band_ids must be an array\"}");
  }
  bool multi = cJSON_IsArray(bands);
  size_t band_count = multi ? (size_t)cJSON_GetArraySize(bands) : 1;
  if (band_count == 0 || band_count > MULTI_SCAN_BANDS_MAX) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"multi-scan accepts 1 to 10 bands\"}");
  }
  if (multi && points > MULTI_SCAN_POINTS_MAX) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"multi-scan is limited to 51 points per band\"}");
  }
  uint32_t starts = 0, stops = 0;
  cJSON *start_item = cJSON_GetObjectItemCaseSensitive(body, "start_hz");
  cJSON *stop_item = cJSON_GetObjectItemCaseSensitive(body, "stop_hz");
  bool have_start = start_item != NULL, have_stop = stop_item != NULL;
  if ((have_start != have_stop) || (multi && have_start) ||
      (have_start && (!json_u32(start_item, &starts) || !json_u32(stop_item, &stops)))) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid scan range\"}");
  }

  dipstick_scan_result_t *scan = malloc(sizeof(*scan));
  cJSON *json = cJSON_CreateObject();
  cJSON *scans = multi ? cJSON_CreateArray() : NULL;
  if (scan == NULL || json == NULL || (multi && scans == NULL)) {
    free(scan); cJSON_Delete(json); cJSON_Delete(scans); cJSON_Delete(body);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  }
  bool seen[DIPSTICK_MAX_BANDS] = {false};
  cJSON *single_result = NULL;
  for (size_t i = 0; i < band_count; i++) {
    cJSON *band_item = multi ? cJSON_GetArrayItem(bands, (int)i) :
                       cJSON_GetObjectItemCaseSensitive(body, "band_id");
    if (!json_u32(band_item, &value) || value >= DIPSTICK_MAX_BANDS || seen[value]) {
      result = DIPSTICK_ERR_INVALID;
      break;
    }
    seen[value] = true;
    dipstick_scan_request_t scan_request = {
      .band_id = (int8_t)value,
      .region_id = (int8_t)region,
      .mode_id = (int8_t)mode,
      .have_range = have_start,
      .start_hz = starts,
      .stop_hz = stops,
      .points = (uint16_t)points,
    };
    result = dipstick_service_scan(&scan_request, scan);
    if (result != DIPSTICK_OK) break;
    if (multi) {
      cJSON *item = cJSON_CreateObject();
      if (item == NULL) { result = DIPSTICK_ERR_OVERFLOW; break; }
      if (cJSON_AddNumberToObject(item, "band_id", value) == NULL ||
          !add_scan(item, scan, false) || !cJSON_AddItemToArray(scans, item)) {
        cJSON_Delete(item);
        result = DIPSTICK_ERR_OVERFLOW;
        break;
      }
    } else {
      single_result = cJSON_CreateObject();
      if (single_result == NULL) { result = DIPSTICK_ERR_OVERFLOW; break; }
      if (cJSON_AddNumberToObject(single_result, "band_id", value) == NULL ||
          !add_scan(single_result, scan, true)) {
        cJSON_Delete(single_result);
        single_result = NULL;
        result = DIPSTICK_ERR_OVERFLOW;
        break;
      }
    }
  }
  free(scan);
  cJSON_Delete(body);
  if (result != DIPSTICK_OK) {
    cJSON_Delete(json); cJSON_Delete(scans); cJSON_Delete(single_result);
    return send_service_error(request, result);
  }
  if (multi) cJSON_AddItemToObject(json, "scans", scans);
  else cJSON_AddItemToObject(json, "scan", single_result);
  return send_json(request, json);
}

static esp_err_t tune_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  uint32_t frequency;
  if (!json_u32(cJSON_GetObjectItemCaseSensitive(body, "frequency_hz"), &frequency)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"frequency_hz is required\"}");
  }
  cJSON_Delete(body);
  dipstick_tune_result_t result;
  int status = dipstick_service_tune(frequency, &result);
  if (status != DIPSTICK_OK) return send_service_error(request, status);
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  cJSON_AddNumberToObject(json, "frequency_hz", result.frequency_hz);
  cJSON_AddNumberToObject(json, "calibration_slot", result.calibration_slot);
  cJSON_AddNumberToObject(json, "calibration_state", result.calibration_state);
  add_swr(json, "swr", result.swr100);
  add_scaled(json, "resistance_ohms", result.resistance_tenths, 10.0);
  add_scaled(json, "reactance_ohms", result.reactance_tenths, 10.0);
  return send_json(request, json);
}

static esp_err_t chart_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  const char *kind;
  uint32_t start_hz, stop_hz;
  uint16_t points;
  bool valid = json_string(body, "kind", &kind) &&
               json_sweep_range(body, &start_hz, &stop_hz, &points);
  if (!valid || strcmp(kind, "loss") != 0) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"kind must be loss and the sweep range must be valid\"}");
  }
  cJSON_Delete(body);
  dipstick_chart_result_t *result = malloc(sizeof(*result));
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  int status = dipstick_service_chart("loss", start_hz, stop_hz, points, result);
  if (status != DIPSTICK_OK) { free(result); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject();
  bool added = json != NULL &&
               cJSON_AddStringToObject(json, "type", "loss") != NULL &&
               add_measurement_points(json, "points", "loss_db",
                                      result->points, result->point_count);
  free(result);
  if (!added) {
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  return send_json(request, json);
}

static esp_err_t filter_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  uint32_t start_hz, stop_hz;
  uint16_t points;
  bool valid = json_sweep_range(body, &start_hz, &stop_hz, &points);
  cJSON_Delete(body);
  if (!valid)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"start_hz, stop_hz, and points must describe a valid sweep\"}");

  dipstick_filter_result_t *result = malloc(sizeof(*result));
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  int status = dipstick_service_filter(start_hz, stop_hz, points, result);
  if (status != DIPSTICK_OK) { free(result); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject();
  bool added = json != NULL &&
               cJSON_AddNumberToObject(json, "filter_type", result->filter_type) != NULL &&
               add_scaled(json, "peak_db", result->peak_hundredths, 100.0) &&
               cJSON_AddNumberToObject(json, "peak_hz", result->peak_hz) != NULL &&
               cJSON_AddNumberToObject(json, "notch_hz", result->notch_hz) != NULL &&
               cJSON_AddNumberToObject(json, "pass_low_hz", result->pass_low_hz) != NULL &&
               cJSON_AddNumberToObject(json, "pass_high_hz", result->pass_high_hz) != NULL &&
               add_measurement_points(json, "points", "level_db",
                                      result->points, result->point_count);
  free(result);
  if (!added) {
    cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  return send_json(request, json);
}

static esp_err_t choke_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  dipstick_choke_result_t *result = malloc(sizeof(*result));
  if (result == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  int status = dipstick_service_choke(result);
  if (status != DIPSTICK_OK) { free(result); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject();
  cJSON *bands = cJSON_CreateArray();
  if (json == NULL || bands == NULL) {
    free(result); cJSON_Delete(json); cJSON_Delete(bands);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  for (size_t i = 0; i < result->count; i++) {
    const dipstick_choke_band_t *band = &result->bands[i];
    cJSON *item = cJSON_CreateObject();
    bool added = item != NULL &&
                 cJSON_AddStringToObject(item, "name", band->name) != NULL &&
                 cJSON_AddBoolToObject(item, "valid", band->valid) != NULL;
    if (added && band->valid)
      added = add_scaled(item, "blocking_db", band->blocking_hundredths, 100.0) &&
              add_integer(item, "impedance_ohms", band->impedance_ohms);
    else if (added)
      added = cJSON_AddNullToObject(item, "blocking_db") != NULL &&
              cJSON_AddNullToObject(item, "impedance_ohms") != NULL;
    if (!added || !cJSON_AddItemToArray(bands, item)) {
      cJSON_Delete(item); cJSON_Delete(bands); cJSON_Delete(json); free(result);
      return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "out of memory");
    }
  }
  free(result);
  if (!cJSON_AddItemToObject(json, "bands", bands)) {
    cJSON_Delete(bands); cJSON_Delete(json);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  }
  return send_json(request, json);
}

static esp_err_t calibration_get_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  dipstick_calibration_t calibration;
  int result = dipstick_service_calibration("status", 0, &calibration);
  if (result != DIPSTICK_OK) return send_service_error(request, result);
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  add_calibration(json, &calibration);
  return send_json(request, json);
}

static esp_err_t calibration_post_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  const char *action;
  bool confirm;
  uint32_t range = 0;
  cJSON *range_item = cJSON_GetObjectItemCaseSensitive(body, "range");
  if (!json_string(body, "action", &action) || strcmp(action, "status") == 0 ||
      !json_bool(body, "confirm", &confirm) || !confirm ||
      (strcmp(action, "begin") == 0 && !json_u32(range_item, &range))) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"action, confirmation, and calibration range are required\"}");
  }
  dipstick_calibration_t calibration;
  int result = dipstick_service_calibration(action, (int)range, &calibration);
  cJSON_Delete(body);
  if (result != DIPSTICK_OK) return send_service_error(request, result);
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  add_calibration(json, &calibration);
  return send_json(request, json);
}

static esp_err_t cable_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  if (request->content_len > 0) {
    cJSON *body = NULL;
    if (receive_json(request, &body) != DIPSTICK_OK)
      return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
    cJSON_Delete(body);
  }
  dipstick_cable_result_t *result = malloc(sizeof(*result));
  if (result == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  int status = dipstick_service_cable(result);
  if (status != DIPSTICK_OK) { free(result); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject(), *points = cJSON_CreateArray();
  if (json == NULL || points == NULL) {
    free(result); cJSON_Delete(json); cJSON_Delete(points);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  }
  cJSON_AddNumberToObject(json, "flags", result->flags);
  add_integer(json, "delay_ps", result->delay_ps);
  cJSON_AddNumberToObject(json, "low_hz", result->low_hz);
  cJSON_AddNumberToObject(json, "high_hz", result->high_hz);
  add_scaled(json, "loss_low_db", result->loss_low_hundredths, 100.0);
  add_scaled(json, "loss_high_db", result->loss_high_hundredths, 100.0);
  for (size_t i = 0; i < result->point_count; i++) {
    cJSON *point = cJSON_CreateObject();
    if (point == NULL) continue;
    cJSON_AddNumberToObject(point, "frequency_hz", result->points[i].frequency_hz);
    add_scaled(point, "loss_db", result->points[i].loss_hundredths, 100.0);
    cJSON_AddItemToArray(points, point);
  }
  cJSON_AddItemToObject(json, "loss_points", points);
  free(result);
  return send_json(request, json);
}

static esp_err_t coax_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  const char *action;
  if (!json_string(body, "action", &action)) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"action must be open or short\"}");
  }
  dipstick_coax_result_t result;
  int status = dipstick_service_coax(action, &result);
  cJSON_Delete(body);
  if (status != DIPSTICK_OK) return send_service_error(request, status);
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  cJSON_AddNumberToObject(json, "status", result.status);
  cJSON_AddNumberToObject(json, "flags", result.flags);
  add_scaled(json, "z0_ohms", result.z0_hundredths, 100.0);
  add_integer(json, "delay_ps", result.delay_ps);
  cJSON_AddNumberToObject(json, "low_hz", result.low_hz);
  cJSON_AddNumberToObject(json, "high_hz", result.high_hz);
  add_scaled(json, "loss_low_db", result.loss_low_hundredths, 100.0);
  add_scaled(json, "loss_high_db", result.loss_high_hundredths, 100.0);
  return send_json(request, json);
}

static void add_saved_result(cJSON *object, const dipstick_saved_result_t *saved,
                             bool include_curve)
{
  cJSON_AddNumberToObject(object, "index", saved->index);
  cJSON_AddNumberToObject(object, "sequence", saved->sequence);
  cJSON_AddNumberToObject(object, "band_id", saved->band_id);
  add_swr(object, "swr", saved->swr100);
  cJSON_AddNumberToObject(object, "dip_hz", saved->dip_hz);
  cJSON_AddNumberToObject(object, "start_hz", saved->start_hz);
  cJSON_AddNumberToObject(object, "stop_hz", saved->stop_hz);
  if (include_curve) {
    cJSON *curve = cJSON_CreateArray();
    if (curve == NULL) return;
    for (size_t i = 0; i < saved->curve_count; i++) {
      cJSON *value = saved->curve[i] == UINT16_MAX ? cJSON_CreateNull() :
                     cJSON_CreateNumber(saved->curve[i] / 100.0);
      if (value == NULL || !cJSON_AddItemToArray(curve, value)) {
        cJSON_Delete(value); cJSON_Delete(curve); return;
      }
    }
    cJSON_AddItemToObject(object, "swr_curve", curve);
  }
}

static bool query_u16(httpd_req_t *request, const char *key, uint16_t *value)
{
  char query[96], text[16];
  if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, key, text, sizeof(text)) != ESP_OK || *text == '\0')
    return false;
  uint32_t parsed = 0;
  for (const char *p = text; *p; p++) {
    if (*p < '0' || *p > '9') return false;
    uint32_t digit = (uint32_t)(*p - '0');
    if (parsed > (UINT16_MAX - digit) / 10) return false;
    parsed = parsed * 10 + digit;
  }
  if (parsed == 0) return false;
  *value = (uint16_t)parsed;
  return true;
}

static esp_err_t results_get_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  char query[96], compare_text[16], with_text[16];
  bool have_query = httpd_req_get_url_query_str(request, query, sizeof(query)) == ESP_OK;
  bool compare = have_query && httpd_query_key_value(query, "compare", compare_text, sizeof(compare_text)) == ESP_OK;
  dipstick_results_t *results = malloc(sizeof(*results));
  if (results == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  int status;
  if (compare) {
    uint16_t first, second;
    if (!query_u16(request, "compare", &first) ||
        httpd_query_key_value(query, "with", with_text, sizeof(with_text)) != ESP_OK ||
        !query_u16(request, "with", &second)) {
      free(results);
      return send_error(request, "400 Bad Request", "{\"error\":\"compare and with sequence IDs are required\"}");
    }
    status = dipstick_service_results("compare", first, second, results);
  } else {
    uint16_t sequence;
    if (have_query && httpd_query_key_value(query, "seq", compare_text, sizeof(compare_text)) == ESP_OK) {
      if (!query_u16(request, "seq", &sequence)) {
        free(results);
        return send_error(request, "400 Bad Request", "{\"error\":\"invalid result sequence\"}");
      }
      status = dipstick_service_results("get", sequence, 0, results);
    } else {
      status = dipstick_service_results("list", 0, 0, results);
    }
  }
  if (status != DIPSTICK_OK) { free(results); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject(), *items = cJSON_CreateArray();
  if (json == NULL || items == NULL) {
    free(results); cJSON_Delete(json); cJSON_Delete(items);
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  }
  for (size_t i = 0; i < results->count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL) continue;
    add_saved_result(item, &results->items[i], results->items[i].curve_loaded);
    cJSON_AddItemToArray(items, item);
  }
  cJSON_AddItemToObject(json, "results", items);
  free(results);
  return send_json(request, json);
}

static esp_err_t results_post_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  cJSON *body = NULL;
  if (receive_json(request, &body) != DIPSTICK_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid JSON body\"}");
  const char *action;
  bool confirm;
  if (!json_string(body, "action", &action) || strcmp(action, "save") != 0 ||
      !json_bool(body, "confirm", &confirm) || !confirm) {
    cJSON_Delete(body);
    return send_error(request, "400 Bad Request", "{\"error\":\"confirmed save action required\"}");
  }
  dipstick_results_t *results = malloc(sizeof(*results));
  cJSON_Delete(body);
  if (results == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  int status = dipstick_service_results("save", 0, 0, results);
  if (status != DIPSTICK_OK) { free(results); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) { free(results); return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory"); }
  cJSON_AddNumberToObject(json, "index", results->affected_index);
  cJSON_AddNumberToObject(json, "sequence", results->affected_sequence);
  free(results);
  return send_json(request, json);
}

static esp_err_t results_delete_handler(httpd_req_t *request)
{
  if (!require_authorization(request)) return ESP_OK;
  char query[96], confirm_text[8];
  uint16_t sequence;
  if (!query_u16(request, "seq", &sequence) ||
      httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "confirm", confirm_text, sizeof(confirm_text)) != ESP_OK ||
      strcmp(confirm_text, "true") != 0)
    return send_error(request, "400 Bad Request", "{\"error\":\"sequence and confirm=true are required\"}");
  dipstick_results_t *results = malloc(sizeof(*results));
  if (results == NULL) return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
  int status = dipstick_service_results("delete", sequence, 0, results);
  if (status != DIPSTICK_OK) { free(results); return send_service_error(request, status); }
  cJSON *json = cJSON_CreateObject();
  if (json == NULL) { free(results); return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory"); }
  cJSON_AddNumberToObject(json, "deleted_sequence", results->affected_sequence);
  free(results);
  return send_json(request, json);
}

static esp_err_t ota_handler(httpd_req_t *request)
{
  add_ota_cors_headers(request);
  if (!require_authorization(request))
    return ESP_OK;
  const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
  if (partition == NULL || request->content_len == 0 ||
      request->content_len > partition->size)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid firmware size\"}");

  esp_ota_handle_t ota_handle;
  esp_err_t err = esp_ota_begin(partition, request->content_len, &ota_handle);
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error", "{\"error\":\"OTA begin failed\"}");

  char buffer[1024];
  size_t remaining = request->content_len;
  while (remaining > 0) {
    size_t chunk_size = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
    int count = httpd_req_recv(request, buffer, chunk_size);
    if (count <= 0) {
      esp_ota_abort(ota_handle);
      return ESP_FAIL;
    }
    err = esp_ota_write(ota_handle, buffer, count);
    if (err != ESP_OK) {
      esp_ota_abort(ota_handle);
      return send_error(request, "500 Internal Server Error", "{\"error\":\"OTA write failed\"}");
    }
    remaining -= count;
  }

  err = esp_ota_end(ota_handle);
  if (err != ESP_OK)
    return send_error(request, "400 Bad Request", "{\"error\":\"invalid firmware image\"}");
  err = esp_ota_set_boot_partition(partition);
  if (err != ESP_OK)
    return send_error(request, "500 Internal Server Error", "{\"error\":\"OTA activation failed\"}");

  httpd_resp_set_type(request, "application/json");
  httpd_resp_sendstr(request, "{\"ok\":true,\"restarting\":true}");
  vTaskDelay(pdMS_TO_TICKS(500));
  esp_restart();
  return ESP_OK;
}

#define MCP_REQUEST_TASK_STACK_SIZE 16384U
#define MCP_HTTP_HEADER_MAX 256U
#define MCP_AUTH_HEADER_SIZE (sizeof("Bearer ") + MCP_SETTINGS_BEARER_KEY_LENGTH)

typedef struct {
  httpd_req_t *request;
  bool has_origin;
  char origin[MCP_SETTINGS_ALLOWED_ORIGINS_MAX + 1U];
} mcp_async_request_t;

static bool web_server_mcp_try_h4_lock(void *context)
{
  (void)context;
  return h4_operation_lock != NULL &&
         xSemaphoreTake(h4_operation_lock, 0) == pdTRUE;
}

static void web_server_mcp_unlock_h4(void *context)
{
  (void)context;
  if (h4_operation_lock != NULL)
    xSemaphoreGive(h4_operation_lock);
}

static bool web_server_mcp_get_capabilities(
    void *context, dipstick_capabilities_t *capabilities)
{
  (void)context;
  if (capabilities == NULL || capabilities_lock == NULL ||
      xSemaphoreTake(capabilities_lock, pdMS_TO_TICKS(100)) != pdTRUE)
    return false;
  bool available = startup_capabilities_loaded &&
                   capabilities_state == CAPABILITIES_READY;
  if (available)
    *capabilities = startup_capabilities;
  xSemaphoreGive(capabilities_lock);
  return available;
}

static void web_server_mcp_set_capabilities(
    void *context, const dipstick_capabilities_t *capabilities)
{
  (void)context;
  if (capabilities == NULL || capabilities_lock == NULL ||
      xSemaphoreTake(capabilities_lock, portMAX_DELAY) != pdTRUE)
    return;
  startup_capabilities = *capabilities;
  startup_capabilities_loaded = true;
  capabilities_state = CAPABILITIES_READY;
  capabilities_error = DIPSTICK_OK;
  xSemaphoreGive(capabilities_lock);
}

static void mcp_add_cors_headers(httpd_req_t *request, const char *origin,
                                 bool has_origin)
{
  if (!has_origin)
    return;
  httpd_resp_set_hdr(request, "Access-Control-Allow-Origin", origin);
  httpd_resp_set_hdr(request, "Vary", "Origin");
  httpd_resp_set_hdr(request, "Access-Control-Expose-Headers",
                     "MCP-Protocol-Version");
}

static bool mcp_read_origin(httpd_req_t *request,
                            const mcp_settings_t *settings, char *origin,
                            size_t origin_size, bool *has_origin)
{
  if (request == NULL || settings == NULL || origin == NULL ||
      origin_size == 0 || has_origin == NULL)
    return false;
  *has_origin = false;
  origin[0] = '\0';
  size_t length = httpd_req_get_hdr_value_len(request, "Origin");
  if (length == 0) {
    char empty_origin[2];
    if (httpd_req_get_hdr_value_str(request, "Origin", empty_origin,
                                    sizeof(empty_origin)) == ESP_OK)
      return false;
    return true;
  }
  if (length >= origin_size ||
      httpd_req_get_hdr_value_str(request, "Origin", origin,
                                  origin_size) != ESP_OK)
    return false;
  *has_origin = true;
  return origin[0] != '\0' &&
         mcp_settings_origin_allowed(settings, origin);
}

static esp_err_t mcp_http_error(httpd_req_t *request, const char *status,
                                const char *message, const char *origin,
                                bool has_origin, bool challenge)
{
  mcp_add_cors_headers(request, origin, has_origin);
  if (challenge)
    httpd_resp_set_hdr(request, "WWW-Authenticate", "Bearer");
  return send_error(request, status, message);
}

static bool mcp_authorization_header_valid(httpd_req_t *request)
{
  size_t length = httpd_req_get_hdr_value_len(request, "Authorization");
  if (length != MCP_AUTH_HEADER_SIZE - 1U)
    return false;
  char authorization[MCP_AUTH_HEADER_SIZE];
  if (httpd_req_get_hdr_value_str(request, "Authorization", authorization,
                                  sizeof(authorization)) != ESP_OK ||
      strncasecmp(authorization, "Bearer ", sizeof("Bearer ") - 1U) != 0)
    return false;
  return mcp_settings_authorize_key(authorization + sizeof("Bearer ") - 1U);
}

static bool mcp_accepts_media_type(const char *accept, const char *media_type)
{
  if (accept == NULL)
    return false;
  size_t media_type_length = strlen(media_type);
  const char *cursor = accept;
  while (*cursor != '\0') {
    while (*cursor == ' ' || *cursor == '\t' || *cursor == ',')
      cursor++;
    const char *end = cursor;
    while (*end != '\0' && *end != ',' && *end != ';')
      end++;
    const char *trimmed_end = end;
    while (trimmed_end > cursor &&
           (trimmed_end[-1] == ' ' || trimmed_end[-1] == '\t'))
      trimmed_end--;
    if ((size_t)(trimmed_end - cursor) == media_type_length &&
        strncasecmp(cursor, media_type, media_type_length) == 0)
      return true;
    cursor = end;
    while (*cursor != '\0' && *cursor != ',')
      cursor++;
  }
  return false;
}

static bool mcp_http_headers_valid(httpd_req_t *request)
{
  char content_type[MCP_HTTP_HEADER_MAX];
  char accept[MCP_HTTP_HEADER_MAX];
  size_t content_type_length =
      httpd_req_get_hdr_value_len(request, "Content-Type");
  size_t accept_length = httpd_req_get_hdr_value_len(request, "Accept");
  if (content_type_length == 0 || content_type_length >= sizeof(content_type) ||
      accept_length == 0 || accept_length >= sizeof(accept) ||
      httpd_req_get_hdr_value_str(request, "Content-Type", content_type,
                                  sizeof(content_type)) != ESP_OK ||
      httpd_req_get_hdr_value_str(request, "Accept", accept,
                                  sizeof(accept)) != ESP_OK)
    return false;
  const size_t json_length = sizeof("application/json") - 1U;
  if (strncasecmp(content_type, "application/json", json_length) != 0 ||
      (content_type[json_length] != '\0' && content_type[json_length] != ';' &&
       content_type[json_length] != ' ' && content_type[json_length] != '\t'))
    return false;
  char *content_suffix = content_type + json_length;
  while (*content_suffix == ' ' || *content_suffix == '\t')
    content_suffix++;
  if (*content_suffix != '\0' && *content_suffix != ';')
    return false;
  return mcp_accepts_media_type(accept, "application/json") &&
         mcp_accepts_media_type(accept, "text/event-stream");
}

static bool mcp_request_authorized(httpd_req_t *request,
                                   mcp_settings_t *settings,
                                   char *origin, size_t origin_size,
                                   bool *has_origin, esp_err_t *response)
{
  if (mcp_settings_get(settings) != ESP_OK) {
    *response = mcp_http_error(request, "500 Internal Server Error",
                               "{\"error\":\"MCP settings unavailable\"}",
                               NULL, false, false);
    return false;
  }
  if (!mcp_read_origin(request, settings, origin, origin_size, has_origin)) {
    *response = mcp_http_error(request, "403 Forbidden",
                               "{\"error\":\"Origin is not allowed\"}",
                               NULL, false, false);
    return false;
  }
  if (!settings->enabled) {
    *response = mcp_http_error(request, "404 Not Found",
                               "{\"error\":\"MCP service is disabled\"}",
                               origin, *has_origin, false);
    return false;
  }
  if (!settings->key_configured ||
      !mcp_authorization_header_valid(request)) {
    *response = mcp_http_error(request, "401 Unauthorized",
                               "{\"error\":\"valid MCP Bearer key required\"}",
                               origin, *has_origin, true);
    return false;
  }
  return true;
}

static void mcp_request_task(void *context)
{
  mcp_async_request_t *work = context;
  mcp_add_cors_headers(work->request, work->origin, work->has_origin);
  mcp_server_handle_http(work->request);
  httpd_req_async_handler_complete(work->request);
  free(work);
  vTaskDelete(NULL);
}

static esp_err_t mcp_post_handler(httpd_req_t *request)
{
  mcp_settings_t settings;
  char origin[MCP_SETTINGS_ALLOWED_ORIGINS_MAX + 1U];
  bool has_origin = false;
  esp_err_t response = ESP_OK;
  if (!mcp_request_authorized(request, &settings, origin, sizeof(origin),
                              &has_origin, &response))
    return response;
  if (!mcp_http_headers_valid(request))
    return mcp_http_error(request, "400 Bad Request",
                          "{\"error\":\"MCP POST requires application/json and both MCP Accept media types\"}",
                          origin, has_origin, false);
  if (request->content_len == 0 ||
      request->content_len > MCP_SERVER_MAX_BODY_SIZE)
    return mcp_http_error(request, "413 Payload Too Large",
                          "{\"error\":\"invalid MCP request size\"}",
                          origin, has_origin, false);

  mcp_async_request_t *work = calloc(1, sizeof(*work));
  if (work == NULL)
    return mcp_http_error(request, "503 Service Unavailable",
                          "{\"error\":\"could not allocate MCP request\"}",
                          origin, has_origin, false);
  response = httpd_req_async_handler_begin(request, &work->request);
  if (response != ESP_OK) {
    free(work);
    return mcp_http_error(request, "503 Service Unavailable",
                          "{\"error\":\"could not queue MCP request\"}",
                          origin, has_origin, false);
  }
  work->has_origin = has_origin;
  strlcpy(work->origin, origin, sizeof(work->origin));
  if (xTaskCreate(mcp_request_task, "mcp_http_request",
                  MCP_REQUEST_TASK_STACK_SIZE, work,
                  tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
    mcp_http_error(work->request, "503 Service Unavailable",
                   "{\"error\":\"could not start MCP request\"}",
                   work->origin, work->has_origin, false);
    httpd_req_async_handler_complete(work->request);
    free(work);
  }
  return ESP_OK;
}

static esp_err_t mcp_get_handler(httpd_req_t *request)
{
  mcp_settings_t settings;
  char origin[MCP_SETTINGS_ALLOWED_ORIGINS_MAX + 1U];
  bool has_origin = false;
  esp_err_t response = ESP_OK;
  if (!mcp_request_authorized(request, &settings, origin, sizeof(origin),
                              &has_origin, &response))
    return response;
  httpd_resp_set_hdr(request, "Allow", "POST, OPTIONS");
  return mcp_http_error(request, "405 Method Not Allowed",
                        "{\"error\":\"MCP server does not provide an SSE stream\"}",
                        origin, has_origin, false);
}

static esp_err_t mcp_options_handler(httpd_req_t *request)
{
  mcp_settings_t settings;
  char origin[MCP_SETTINGS_ALLOWED_ORIGINS_MAX + 1U];
  bool has_origin = false;
  if (mcp_settings_get(&settings) != ESP_OK)
    return mcp_http_error(request, "500 Internal Server Error",
                          "{\"error\":\"MCP settings unavailable\"}",
                          NULL, false, false);
  if (!mcp_read_origin(request, &settings, origin, sizeof(origin),
                       &has_origin) || !has_origin)
    return mcp_http_error(request, "403 Forbidden",
                          "{\"error\":\"Origin is not allowed\"}",
                          NULL, false, false);
  if (!settings.enabled)
    return mcp_http_error(request, "404 Not Found",
                          "{\"error\":\"MCP service is disabled\"}",
                          origin, has_origin, false);
  char method[8];
  if (httpd_req_get_hdr_value_str(request, "Access-Control-Request-Method",
                                  method, sizeof(method)) != ESP_OK ||
      strcmp(method, "POST") != 0)
    return mcp_http_error(request, "403 Forbidden",
                          "{\"error\":\"requested CORS method is not allowed\"}",
                          NULL, false, false);
  mcp_add_cors_headers(request, origin, true);
  httpd_resp_set_hdr(request, "Access-Control-Allow-Methods",
                     "POST, OPTIONS");
  httpd_resp_set_hdr(request, "Access-Control-Allow-Headers",
                     "Authorization, Content-Type, Accept, MCP-Protocol-Version");
  httpd_resp_set_hdr(request, "Access-Control-Max-Age", "600");
  httpd_resp_set_status(request, "204 No Content");
  return httpd_resp_send(request, NULL, 0);
}

static void h4_async_request_task(void *context)
{
  h4_async_request_t *work = context;
  work->handler(work->request);
  xSemaphoreGive(h4_operation_lock);
  httpd_req_async_handler_complete(work->request);
  free(work);
  vTaskDelete(NULL);
}

static esp_err_t async_h4_handler(httpd_req_t *request)
{
  if (!require_authorization(request))
    return ESP_OK;
  const h4_async_route_t *route = request->user_ctx;
  if (route == NULL || route->handler == NULL)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"invalid H4 route\"}");
  if (xSemaphoreTake(h4_operation_lock, 0) != pdTRUE)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"another NanoVNA operation is in progress\"}");

  h4_async_request_t *work = malloc(sizeof(*work));
  if (work == NULL) {
    xSemaphoreGive(h4_operation_lock);
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"not enough memory for H4 request\"}");
  }

  esp_err_t err = httpd_req_async_handler_begin(request, &work->request);
  if (err != ESP_OK) {
    free(work);
    xSemaphoreGive(h4_operation_lock);
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"could not queue H4 request\"}");
  }
  work->handler = route->handler;

  if (xTaskCreate(h4_async_request_task, "h4_http_request",
                  H4_REQUEST_TASK_STACK_SIZE, work,
                  tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
    send_error(work->request, "503 Service Unavailable",
               "{\"error\":\"could not start H4 request\"}");
    httpd_req_async_handler_complete(work->request);
    free(work);
    xSemaphoreGive(h4_operation_lock);
  }
  return ESP_OK;
}

esp_err_t web_server_start(void)
{
  esp_err_t err = mcp_settings_init();
  if (err != ESP_OK)
    return err;
  dipstick_service_init(service_uart, NULL, CONFIG_DIPSTICK_COMMAND_TIMEOUT_MS);
  capabilities_lock = xSemaphoreCreateMutex();
  h4_operation_lock = xSemaphoreCreateBinary();
  if (capabilities_lock == NULL || h4_operation_lock == NULL)
    return ESP_ERR_NO_MEM;
  xSemaphoreGive(h4_operation_lock);
  capabilities_state = CAPABILITIES_EMPTY;
  startup_capabilities_loaded = false;
  static const mcp_server_backend_t mcp_backend = {
    .try_h4_lock = web_server_mcp_try_h4_lock,
    .unlock_h4 = web_server_mcp_unlock_h4,
    .get_capabilities = web_server_mcp_get_capabilities,
    .set_capabilities = web_server_mcp_set_capabilities,
  };
  mcp_server_init(&mcp_backend);
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.stack_size = 8192;
  config.max_uri_handlers = 72;
  config.uri_match_fn = httpd_uri_match_wildcard;
  config.recv_wait_timeout = 180;
  config.send_wait_timeout = 180;
  err = httpd_start(&server, &config);
  if (err != ESP_OK)
    return err;

  static h4_async_route_t async_command_route = {.handler = command_handler};
  static h4_async_route_t async_scan_route = {.handler = scan_handler};
  static h4_async_route_t async_tune_route = {.handler = tune_handler};
  static h4_async_route_t async_chart_route = {.handler = chart_handler};
  static h4_async_route_t async_filter_route = {.handler = filter_handler};
  static h4_async_route_t async_choke_route = {.handler = choke_handler};
  static h4_async_route_t async_calibration_get_route = {
    .handler = calibration_get_handler
  };
  static h4_async_route_t async_calibration_post_route = {
    .handler = calibration_post_handler
  };
  static h4_async_route_t async_cable_route = {.handler = cable_handler};
  static h4_async_route_t async_coax_route = {.handler = coax_handler};
  static h4_async_route_t async_results_get_route = {
    .handler = results_get_handler
  };
  static h4_async_route_t async_results_post_route = {
    .handler = results_post_handler
  };
  static h4_async_route_t async_results_delete_route = {
    .handler = results_delete_handler
  };
  static h4_async_route_t async_sd_files_route = {.handler = sd_files_handler};
  static h4_async_route_t async_sd_read_route = {.handler = sd_read_handler};
  static h4_async_route_t async_sd_import_route = {.handler = sd_import_handler};
  const httpd_uri_t routes[] = {
    {.uri = "/", .method = HTTP_GET, .handler = index_handler},
    {.uri = "/dipdesk*", .method = HTTP_GET, .handler = dipdesk_handler},
    {.uri = "/api/v1/status", .method = HTTP_GET, .handler = status_handler},
#if CONFIG_IDF_TARGET_ESP32C5
    {.uri = "/api/v1/battery", .method = HTTP_GET, .handler = battery_status_handler},
    {.uri = "/api/v1/user-led", .method = HTTP_GET, .handler = user_led_handler},
    {.uri = "/api/v1/user-led", .method = HTTP_POST, .handler = user_led_handler},
#endif
    {.uri = "/api/v1/board-info", .method = HTTP_GET, .handler = board_info_handler},
    {.uri = "/api/v1/auth/login", .method = HTTP_OPTIONS, .handler = ota_cors_preflight_handler},
    {.uri = "/api/v1/auth/login", .method = HTTP_POST, .handler = auth_login_handler},
    {.uri = "/api/v1/auth/logout", .method = HTTP_POST, .handler = auth_logout_handler},
    {.uri = "/api/v1/auth/credentials", .method = HTTP_POST, .handler = auth_credentials_handler},
    {.uri = "/api/v1/wifi/status", .method = HTTP_GET, .handler = wifi_status_handler},
    {.uri = "/api/v1/wifi/scan", .method = HTTP_GET, .handler = wifi_scan_handler},
    {.uri = "/api/v1/wifi/connect", .method = HTTP_POST, .handler = wifi_connect_handler},
    {.uri = "/api/v1/wifi/forget", .method = HTTP_POST, .handler = wifi_forget_handler},
    {.uri = "/api/v1/serial/settings", .method = HTTP_GET, .handler = serial_settings_get_handler},
    {.uri = "/api/v1/serial/settings", .method = HTTP_POST, .handler = serial_settings_post_handler},
    {.uri = "/api/v1/mcp/settings", .method = HTTP_GET, .handler = mcp_settings_get_handler},
    {.uri = "/api/v1/mcp/settings", .method = HTTP_POST, .handler = mcp_settings_post_handler},
    {.uri = "/api/v1/mcp/key", .method = HTTP_POST, .handler = mcp_key_rotate_handler},
    {.uri = "/mcp", .method = HTTP_OPTIONS, .handler = mcp_options_handler},
    {.uri = "/mcp", .method = HTTP_POST, .handler = mcp_post_handler},
    {.uri = "/mcp", .method = HTTP_GET, .handler = mcp_get_handler},
    {.uri = "/api/v1/serial/console", .method = HTTP_GET, .handler = serial_console_read_handler},
    {.uri = "/api/v1/capabilities", .method = HTTP_GET, .handler = capabilities_handler},
    {.uri = "/api/v1/scan", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_scan_route},
    {.uri = "/api/v1/tune", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_tune_route},
    {.uri = "/api/v1/chart", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_chart_route},
    {.uri = "/api/v1/filter", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_filter_route},
    {.uri = "/api/v1/choke", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_choke_route},
    {.uri = "/api/v1/calibration", .method = HTTP_GET, .handler = async_h4_handler,
     .user_ctx = &async_calibration_get_route},
    {.uri = "/api/v1/calibration", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_calibration_post_route},
    {.uri = "/api/v1/cable", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_cable_route},
    {.uri = "/api/v1/coax", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_coax_route},
    {.uri = "/api/v1/results", .method = HTTP_GET, .handler = async_h4_handler,
     .user_ctx = &async_results_get_route},
    {.uri = "/api/v1/results", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_results_post_route},
    {.uri = "/api/v1/results", .method = HTTP_DELETE, .handler = async_h4_handler,
     .user_ctx = &async_results_delete_route},
    {.uri = "/api/v1/sd/files", .method = HTTP_GET, .handler = async_h4_handler,
     .user_ctx = &async_sd_files_route},
    {.uri = "/api/v1/sd/read", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_sd_read_route},
    {.uri = "/api/v1/sd/import", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_sd_import_route},
    {.uri = "/api/v1/command", .method = HTTP_POST, .handler = async_h4_handler,
     .user_ctx = &async_command_route},
    {.uri = "/api/v1/uart/baud", .method = HTTP_POST, .handler = uart_baud_handler},
    {.uri = "/api/v1/stm32/bootloader", .method = HTTP_POST, .handler = stm32_bootloader_handler},
    {.uri = "/api/v1/stm32/reset", .method = HTTP_POST, .handler = stm32_reset_handler},
    {.uri = "/api/v1/stm32/firmware", .method = HTTP_POST, .handler = stm32_firmware_handler},
    {.uri = "/api/v1/ota", .method = HTTP_OPTIONS, .handler = ota_cors_preflight_handler},
    {.uri = "/api/v1/ota", .method = HTTP_POST, .handler = ota_handler},
    {.uri = "/*", .method = HTTP_GET, .handler = captive_portal_handler},
    {.uri = "/*", .method = HTTP_HEAD, .handler = captive_portal_handler},
  };
  err = wiki_server_register(server);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to register wiki HTTP routes: %s", esp_err_to_name(err));
    httpd_stop(server);
    server = NULL;
    return err;
  }
  for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
    err = httpd_register_uri_handler(server, &routes[i]);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to register HTTP route %s (method %d, %u/%u): %s",
               routes[i].uri, routes[i].method, (unsigned)i + 1U,
               (unsigned)(sizeof(routes) / sizeof(routes[0])),
               esp_err_to_name(err));
      httpd_stop(server);
      server = NULL;
      return err;
    }
  }
  ESP_LOGI(TAG, "WebGUI and REST API ready");
  return ESP_OK;
}
