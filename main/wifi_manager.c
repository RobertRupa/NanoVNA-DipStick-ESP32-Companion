#include "wifi_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"
#include "captive_portal.h"
#include "wifi_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define STA_CONNECTED_BIT BIT0
#define STA_FAILED_BIT BIT1
#define WIFI_CONNECT_TIMEOUT_MS 30000
#define WIFI_CONNECT_RETRY_LIMIT 3
#define WIFI_RESPONSE_SWITCH_DELAY_MS 1500
#define WIFI_SCAN_MAX_RECORDS 64
#define WIFI_SCAN_LOCK_TIMEOUT_MS 1000

static const char *TAG = "wifi_manager";
static EventGroupHandle_t wifi_events;
static SemaphoreHandle_t operation_mutex;
static esp_netif_t *ap_netif;
static char configured_ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
static char attempt_ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
static char current_ip[WIFI_MANAGER_IP_LENGTH];
static wifi_manager_state_t current_state = WIFI_MANAGER_STATE_AP;
static bool has_saved_credentials;
static bool mdns_running;
static bool access_point_active;
static uint8_t station_retry_count;
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;

typedef struct {
  char ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
  char password[WIFI_MANAGER_PASSWORD_MAX_LENGTH + 1];
} saved_wifi_credentials_t;

static void set_access_point_active(bool active)
{
  portENTER_CRITICAL(&status_lock);
  access_point_active = active;
  portEXIT_CRITICAL(&status_lock);
}

static void start_captive_dns(void)
{
  esp_netif_ip_info_t ip_info;
  esp_err_t err = esp_netif_get_ip_info(ap_netif, &ip_info);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Could not read access point IP for captive DNS: %s",
             esp_err_to_name(err));
    return;
  }

  uint8_t portal_ipv4[4];
  memcpy(portal_ipv4, &ip_info.ip.addr, sizeof(portal_ipv4));
  err = captive_portal_start(portal_ipv4);
  if (err != ESP_OK)
    ESP_LOGW(TAG, "Captive DNS is unavailable: %s", esp_err_to_name(err));
}

static void stop_mdns(void)
{
  if (mdns_running) {
    mdns_free();
    mdns_running = false;
  }
}

static esp_err_t start_mdns(void)
{
  if (mdns_running)
    stop_mdns();

  esp_err_t err = mdns_init();
  if (err != ESP_OK)
    return err;
  mdns_running = true;

  err = mdns_hostname_set(WIFI_MANAGER_HOSTNAME);
  if (err == ESP_OK)
    err = mdns_instance_name_set("NanoVNA-DipStick");
  if (err == ESP_OK)
    err = mdns_service_add("DipStick WebGUI", "_http", "_tcp", 80, NULL, 0);
  if (err != ESP_OK)
    stop_mdns();
  return err;
}

static bool terminal_disconnect_reason(wifi_err_reason_t reason)
{
  switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_802_1X_AUTH_FAILED:
    case WIFI_REASON_BAD_CIPHER_OR_AKM:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
      return true;
    default:
      return false;
  }
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
  (void)arg;
  if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
    xEventGroupClearBits(wifi_events, STA_CONNECTED_BIT);
    wifi_event_sta_disconnected_t *event = event_data;
    wifi_err_reason_t reason = event != NULL ? event->reason :
                                                WIFI_REASON_UNSPECIFIED;
    bool retry = false;
    bool failed = false;
    uint8_t retries_for_log;
    portENTER_CRITICAL(&status_lock);
    current_ip[0] = '\0';
    if (current_state == WIFI_MANAGER_STATE_CONNECTING) {
      if (!wifi_connect_retry_allowed(station_retry_count,
                                      WIFI_CONNECT_RETRY_LIMIT,
                                      terminal_disconnect_reason(reason))) {
        failed = true;
      } else {
        station_retry_count++;
        retry = true;
      }
    } else {
      current_state = WIFI_MANAGER_STATE_DISCONNECTED;
    }
    retries_for_log = station_retry_count;
    portEXIT_CRITICAL(&status_lock);
    ESP_LOGW(TAG, "Station disconnected (reason %u, retry %u/%u)",
             (unsigned)reason, (unsigned)retries_for_log,
             WIFI_CONNECT_RETRY_LIMIT);
    if (retry) {
      esp_err_t err = esp_wifi_connect();
      if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not retry station connection: %s",
                 esp_err_to_name(err));
        failed = true;
      }
    }
    if (failed)
      xEventGroupSetBits(wifi_events, STA_FAILED_BIT);
    return;
  }

  if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    ip_event_got_ip_t *event = event_data;
    char ip[WIFI_MANAGER_IP_LENGTH];
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&event->ip_info.ip));
    portENTER_CRITICAL(&status_lock);
    strlcpy(current_ip, ip, sizeof(current_ip));
    current_state = WIFI_MANAGER_STATE_CONNECTED;
    portEXIT_CRITICAL(&status_lock);
    xEventGroupSetBits(wifi_events, STA_CONNECTED_BIT);
  }
}

static esp_err_t start_access_point(void)
{
  size_t ssid_length = strlen(CONFIG_DIPSTICK_AP_SSID);
  const char *password = CONFIG_DIPSTICK_AP_PASSWORD;
  size_t password_length = strlen(password);
  if (ssid_length == 0 || ssid_length > 32 || password_length < 8 ||
      password_length > 63) {
    ESP_LOGE(TAG, "Invalid access point configuration");
    return ESP_ERR_INVALID_ARG;
  }

  wifi_config_t ap_config = {0};
  memcpy(ap_config.ap.ssid, CONFIG_DIPSTICK_AP_SSID, ssid_length);
  memcpy(ap_config.ap.password, password, password_length);
  ap_config.ap.ssid_len = ssid_length;
  ap_config.ap.channel = 6;
  ap_config.ap.max_connection = 4;
  ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;

  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
  if (err == ESP_OK) {
    err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    if (err == ESP_OK)
      err = esp_wifi_start();
  }
  if (err != ESP_OK)
    return err;

  esp_netif_ip_info_t ip_info;
  err = esp_netif_get_ip_info(ap_netif, &ip_info);
  if (err == ESP_OK) {
    set_access_point_active(true);
    start_captive_dns();
    ESP_LOGI(TAG, "Access point '%s' ready at " IPSTR,
             CONFIG_DIPSTICK_AP_SSID, IP2STR(&ip_info.ip));
  }
  return err;
}

static esp_err_t read_saved_credentials(char *ssid, size_t ssid_size,
                                        char *password, size_t password_size,
                                        bool *found)
{
  *found = false;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open("dip_wifi", NVS_READONLY, &nvs);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return ESP_OK;
  if (err != ESP_OK)
    return err;

  err = nvs_get_str(nvs, "ssid", ssid, &ssid_size);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    err = ESP_OK;
  } else if (err == ESP_OK) {
    err = nvs_get_str(nvs, "password", password, &password_size);
    if (err == ESP_OK) {
      if (!wifi_credentials_valid(ssid, password))
        err = ESP_ERR_INVALID_STATE;
      else
        *found = true;
    }
  }
  nvs_close(nvs);
  return err;
}

static esp_err_t store_credentials(const char *ssid, const char *password)
{
  nvs_handle_t nvs;
  esp_err_t err = nvs_open("dip_wifi", NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  err = nvs_set_str(nvs, "ssid", ssid);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "password", password);
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  return err;
}

static int erase_nvs_key(void *context, const char *key)
{
  nvs_handle_t nvs = *(nvs_handle_t *)context;
  return nvs_erase_key(nvs, key);
}

static int commit_nvs(void *context)
{
  nvs_handle_t nvs = *(nvs_handle_t *)context;
  return nvs_commit(nvs);
}

static void restore_access_point(void)
{
  esp_wifi_disconnect();
  stop_mdns();
  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
  if (err == ESP_OK) {
    set_access_point_active(true);
    start_captive_dns();
  } else {
    ESP_LOGE(TAG, "Could not restore access point mode: %s",
             esp_err_to_name(err));
  }
  xEventGroupClearBits(wifi_events, STA_CONNECTED_BIT);
  portENTER_CRITICAL(&status_lock);
  current_ip[0] = '\0';
  current_state = WIFI_MANAGER_STATE_AP;
  if (!has_saved_credentials)
    configured_ssid[0] = '\0';
  portEXIT_CRITICAL(&status_lock);
}

static esp_err_t connect_station(const char *ssid, const char *password)
{
  wifi_config_t sta_config = {0};
  size_t ssid_length = strlen(ssid);
  size_t password_length = strlen(password);
  memcpy(sta_config.sta.ssid, ssid, ssid_length);
  memcpy(sta_config.sta.password, password, password_length);
  sta_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  sta_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

  portENTER_CRITICAL(&status_lock);
  strlcpy(attempt_ssid, ssid, sizeof(attempt_ssid));
  current_ip[0] = '\0';
  current_state = WIFI_MANAGER_STATE_CONNECTING;
  station_retry_count = 0;
  portEXIT_CRITICAL(&status_lock);
  xEventGroupClearBits(wifi_events, STA_CONNECTED_BIT | STA_FAILED_BIT);
  stop_mdns();

  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
  if (err == ESP_OK)
    err = esp_wifi_disconnect();
  if (err == ESP_ERR_WIFI_NOT_CONNECT)
    err = ESP_OK;
  if (err == ESP_OK)
    err = esp_wifi_set_config(WIFI_IF_STA, &sta_config);
  if (err == ESP_OK)
    err = esp_wifi_connect();
  if (err != ESP_OK) {
    restore_access_point();
    return err;
  }

  EventBits_t bits = xEventGroupWaitBits(
      wifi_events, STA_CONNECTED_BIT | STA_FAILED_BIT, pdTRUE, pdFALSE,
      pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS));
  if ((bits & STA_CONNECTED_BIT) == 0) {
    if (bits & STA_FAILED_BIT)
      ESP_LOGW(TAG, "Wi-Fi association failed; verify network security and signal");
    else
      ESP_LOGW(TAG, "Wi-Fi connection timed out before receiving a DHCP address");
    restore_access_point();
    return (bits & STA_FAILED_BIT) ? ESP_ERR_INVALID_STATE : ESP_ERR_TIMEOUT;
  }

  err = start_mdns();
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Could not start mDNS: %s", esp_err_to_name(err));
    restore_access_point();
    return err;
  }

  ESP_LOGI(TAG, "Connected to configured Wi-Fi; mDNS hostname is %s.local",
           WIFI_MANAGER_HOSTNAME);
  return ESP_OK;
}

static int connect_operation(void *context, const char *ssid,
                             const char *password)
{
  (void)context;
  return connect_station(ssid, password);
}

static int store_operation(void *context, const char *ssid,
                           const char *password)
{
  (void)context;
  return store_credentials(ssid, password);
}

static void switch_to_station_task(void *arg)
{
  (void)arg;
  vTaskDelay(pdMS_TO_TICKS(WIFI_RESPONSE_SWITCH_DELAY_MS));
  wifi_manager_status_t status;
  wifi_manager_get_status(&status);
  if (status.state == WIFI_MANAGER_STATE_CONNECTED) {
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
      set_access_point_active(false);
      captive_portal_stop();
      ESP_LOGI(TAG, "Access point disabled; use http://%s.local/ or %s",
               WIFI_MANAGER_HOSTNAME, status.ip);
    } else {
      ESP_LOGE(TAG, "Could not disable access point: %s", esp_err_to_name(err));
    }
  }
  vTaskDelete(NULL);
}

static void switch_to_access_point_task(void *arg)
{
  (void)arg;
  vTaskDelay(pdMS_TO_TICKS(WIFI_RESPONSE_SWITCH_DELAY_MS));
  esp_wifi_disconnect();
  stop_mdns();
  wifi_config_t empty_config = {0};
  esp_wifi_set_config(WIFI_IF_STA, &empty_config);
  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
  if (err == ESP_OK) {
    set_access_point_active(true);
    xEventGroupClearBits(wifi_events, STA_CONNECTED_BIT);
    portENTER_CRITICAL(&status_lock);
    current_ip[0] = '\0';
    configured_ssid[0] = '\0';
    current_state = WIFI_MANAGER_STATE_AP;
    portEXIT_CRITICAL(&status_lock);
    start_captive_dns();
    ESP_LOGI(TAG, "Returning to access point setup mode");
  } else {
    ESP_LOGE(TAG, "Could not return to access point: %s", esp_err_to_name(err));
  }
  vTaskDelete(NULL);
}

static bool load_saved_configuration(char *ssid, size_t ssid_size,
                                     char *password, size_t password_size)
{
  bool found = false;
  esp_err_t err = read_saved_credentials(ssid, ssid_size, password,
                                         password_size, &found);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Stored Wi-Fi configuration is invalid; using recovery AP");
    return false;
  }
  return found;
}

static void saved_wifi_connect_task(void *arg)
{
  saved_wifi_credentials_t *credentials = arg;
  esp_err_t err = ESP_OK;
  if (xSemaphoreTake(operation_mutex, portMAX_DELAY) == pdTRUE) {
    err = connect_station(credentials->ssid, credentials->password);
    if (err == ESP_OK) {
      err = esp_wifi_set_mode(WIFI_MODE_STA);
      if (err == ESP_OK) {
        set_access_point_active(false);
        captive_portal_stop();
        ESP_LOGI(TAG, "Reconnected to saved Wi-Fi network");
      } else {
        restore_access_point();
      }
    }
    xSemaphoreGive(operation_mutex);
  }
  if (err != ESP_OK)
    ESP_LOGW(TAG, "Could not reconnect; recovery access point remains available");

  memset(credentials, 0, sizeof(*credentials));
  free(credentials);
  vTaskDelete(NULL);
}

esp_err_t wifi_manager_init(void)
{
  esp_err_t err = esp_netif_init();
  if (err != ESP_OK)
    return err;
  err = esp_event_loop_create_default();
  if (err != ESP_OK)
    return err;

  ap_netif = esp_netif_create_default_wifi_ap();
  if (ap_netif == NULL)
    return ESP_ERR_NO_MEM;
  if (esp_netif_create_default_wifi_sta() == NULL)
    return ESP_ERR_NO_MEM;
  err = captive_portal_init();
  if (err != ESP_OK)
    ESP_LOGW(TAG, "Captive portal initialization failed: %s; use the AP URL manually",
             esp_err_to_name(err));

  wifi_events = xEventGroupCreate();
  operation_mutex = xSemaphoreCreateMutex();
  if (wifi_events == NULL || operation_mutex == NULL)
    return ESP_ERR_NO_MEM;

  wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
  err = esp_wifi_init(&init_config);
  if (err != ESP_OK)
    return err;
  err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (err != ESP_OK)
    return err;
  err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                   wifi_event_handler, NULL);
  if (err == ESP_OK)
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     wifi_event_handler, NULL);
  if (err != ESP_OK)
    return err;

  err = start_access_point();
  if (err != ESP_OK)
    return err;

  char ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1] = {0};
  char password[WIFI_MANAGER_PASSWORD_MAX_LENGTH + 1] = {0};
  if (!load_saved_configuration(ssid, sizeof(ssid), password,
                                sizeof(password)))
    return ESP_OK;

  portENTER_CRITICAL(&status_lock);
  has_saved_credentials = true;
  strlcpy(configured_ssid, ssid, sizeof(configured_ssid));
  portEXIT_CRITICAL(&status_lock);

  saved_wifi_credentials_t *credentials = calloc(1, sizeof(*credentials));
  if (credentials == NULL) {
    ESP_LOGW(TAG, "Could not allocate saved Wi-Fi configuration; recovery access point remains available");
    return ESP_OK;
  }
  strlcpy(credentials->ssid, ssid, sizeof(credentials->ssid));
  strlcpy(credentials->password, password, sizeof(credentials->password));
  if (xTaskCreate(saved_wifi_connect_task, "wifi_saved_connect", 4096,
                  credentials, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
    memset(credentials, 0, sizeof(*credentials));
    free(credentials);
    ESP_LOGW(TAG, "Could not schedule saved Wi-Fi connection; recovery access point remains available");
  }
  return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
  if (!wifi_credentials_valid(ssid, password))
    return ESP_ERR_INVALID_ARG;
  if (xSemaphoreTake(operation_mutex, pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS)) !=
      pdTRUE)
    return ESP_ERR_TIMEOUT;

  int operation_error = ESP_OK;
  wifi_config_apply_result_t result = wifi_config_apply(
      ssid, password, connect_operation, store_operation, NULL,
      &operation_error);
  esp_err_t err = (esp_err_t)operation_error;
  if (result == WIFI_CONFIG_APPLY_INVALID)
    err = ESP_ERR_INVALID_ARG;
  else if (result == WIFI_CONFIG_APPLY_STORE_FAILED) {
    ESP_LOGE(TAG, "Could not save Wi-Fi configuration: %s",
             esp_err_to_name(err));
    restore_access_point();
  } else if (result == WIFI_CONFIG_APPLY_OK) {
    portENTER_CRITICAL(&status_lock);
    strlcpy(configured_ssid, ssid, sizeof(configured_ssid));
    has_saved_credentials = true;
    portEXIT_CRITICAL(&status_lock);
    err = ESP_OK;
  }
  xSemaphoreGive(operation_mutex);
  return err;
}

void wifi_manager_complete_connect_response(void)
{
  if (xTaskCreate(switch_to_station_task, "wifi_to_sta", 3072, NULL, 5,
                  NULL) != pdPASS)
    ESP_LOGE(TAG, "Could not schedule access point shutdown");
}

esp_err_t wifi_manager_forget(void)
{
  if (xSemaphoreTake(operation_mutex, pdMS_TO_TICKS(WIFI_CONNECT_TIMEOUT_MS)) !=
      pdTRUE)
    return ESP_ERR_TIMEOUT;

  nvs_handle_t nvs;
  esp_err_t err = nvs_open("dip_wifi", NVS_READWRITE, &nvs);
  if (err == ESP_OK) {
    err = wifi_config_forget(erase_nvs_key, commit_nvs, &nvs,
                             ESP_ERR_NVS_NOT_FOUND);
    nvs_close(nvs);
  } else if (err == ESP_ERR_NVS_NOT_FOUND) {
    err = ESP_OK;
  }

  if (err == ESP_OK) {
    portENTER_CRITICAL(&status_lock);
    has_saved_credentials = false;
    portEXIT_CRITICAL(&status_lock);
  }
  xSemaphoreGive(operation_mutex);
  return err;
}

void wifi_manager_complete_forget_response(void)
{
  if (xTaskCreate(switch_to_access_point_task, "wifi_to_ap", 3072, NULL, 5,
                  NULL) != pdPASS)
    ESP_LOGE(TAG, "Could not schedule access point recovery");
}

void wifi_manager_get_status(wifi_manager_status_t *status)
{
  if (status == NULL)
    return;

  memset(status, 0, sizeof(*status));
  bool ap_active;
  portENTER_CRITICAL(&status_lock);
  status->state = current_state;
  status->configured = has_saved_credentials;
  strlcpy(status->ssid, configured_ssid, sizeof(status->ssid));
  strlcpy(status->ip, current_ip, sizeof(status->ip));
  ap_active = access_point_active;
  portEXIT_CRITICAL(&status_lock);

  wifi_mode_t mode = WIFI_MODE_NULL;
  bool mode_available = esp_wifi_get_mode(&mode) == ESP_OK;
  if (mode_available) {
    switch (mode) {
      case WIFI_MODE_AP:
        strlcpy(status->mode, "AP", sizeof(status->mode));
        break;
      case WIFI_MODE_STA:
        strlcpy(status->mode, "STA", sizeof(status->mode));
        break;
      case WIFI_MODE_APSTA:
        strlcpy(status->mode, "AP+STA", sizeof(status->mode));
        break;
      case WIFI_MODE_NULL:
        strlcpy(status->mode, "OFF", sizeof(status->mode));
        break;
      default: strlcpy(status->mode, "unknown", sizeof(status->mode)); break;
    }
  } else {
    strlcpy(status->mode, "unknown", sizeof(status->mode));
  }

  if (mode_available && status->state == WIFI_MANAGER_STATE_CONNECTED &&
      (mode == WIFI_MODE_STA || mode == WIFI_MODE_APSTA)) {
    wifi_ap_record_t ap_record = {0};
    if (esp_wifi_sta_get_ap_info(&ap_record) == ESP_OK) {
      size_t ssid_length = 0;
      while (ssid_length < sizeof(ap_record.ssid) &&
             ap_record.ssid[ssid_length] != '\0')
        ssid_length++;
      memcpy(status->connected_ssid, ap_record.ssid, ssid_length);
      status->connected_ssid[ssid_length] = '\0';
      status->rssi = ap_record.rssi;
      status->station_connected = true;
    }
  }

  if (status->state == WIFI_MANAGER_STATE_CONNECTED && status->ip[0] != '\0') {
    strlcpy(status->webgui_ip, status->ip, sizeof(status->webgui_ip));
  } else if (ap_active && ap_netif != NULL) {
    esp_netif_ip_info_t ip_info;
    if (esp_netif_get_ip_info(ap_netif, &ip_info) == ESP_OK)
      snprintf(status->webgui_ip, sizeof(status->webgui_ip), IPSTR,
               IP2STR(&ip_info.ip));
  }
}

bool wifi_manager_access_point_active(void)
{
  portENTER_CRITICAL(&status_lock);
  bool active = access_point_active;
  portEXIT_CRITICAL(&status_lock);
  return active;
}

static const char *wifi_security_name(wifi_auth_mode_t authmode)
{
  switch (authmode) {
    case WIFI_AUTH_OPEN: return "Open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA-PSK";
    case WIFI_AUTH_WPA2_PSK: return "WPA2-PSK";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2-PSK";
    case WIFI_AUTH_ENTERPRISE: return "WPA2-Enterprise";
    case WIFI_AUTH_WPA3_PSK: return "WPA3-PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3-PSK";
    case WIFI_AUTH_WAPI_PSK: return "WAPI-PSK";
    case WIFI_AUTH_OWE: return "OWE";
    case WIFI_AUTH_WPA3_ENT_192: return "WPA3-Enterprise";
    case WIFI_AUTH_DPP: return "DPP";
    case WIFI_AUTH_WPA3_ENTERPRISE: return "WPA3-Enterprise";
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE: return "WPA2/WPA3-Enterprise";
    case WIFI_AUTH_WPA_ENTERPRISE: return "WPA-Enterprise";
    default: return "Unknown";
  }
}

static void add_scan_record(const wifi_ap_record_t *record,
                            wifi_manager_network_t *networks,
                            size_t *count, size_t capacity)
{
  size_t ssid_length = 0;
  while (ssid_length < sizeof(record->ssid) && record->ssid[ssid_length] != 0)
    ssid_length++;
  if (ssid_length == 0 || ssid_length > WIFI_MANAGER_SSID_MAX_LENGTH)
    return;

  char ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
  memcpy(ssid, record->ssid, ssid_length);
  ssid[ssid_length] = '\0';

  size_t destination = *count;
  for (size_t i = 0; i < *count; i++) {
    if (strcmp(networks[i].ssid, ssid) == 0) {
      if (record->rssi <= networks[i].rssi)
        return;
      destination = i;
      break;
    }
  }

  if (destination == *count && *count == capacity) {
    destination = 0;
    for (size_t i = 1; i < *count; i++) {
      if (networks[i].rssi < networks[destination].rssi)
        destination = i;
    }
    if (record->rssi <= networks[destination].rssi)
      return;
  } else if (destination == *count) {
    (*count)++;
  }

  wifi_manager_network_t *network = &networks[destination];
  memcpy(network->ssid, ssid, ssid_length + 1);
  network->rssi = record->rssi;
  strlcpy(network->security, wifi_security_name(record->authmode),
          sizeof(network->security));
}

esp_err_t wifi_manager_scan(wifi_manager_network_t *networks,
                            size_t capacity, size_t *count)
{
  if (networks == NULL || capacity == 0 || count == NULL)
    return ESP_ERR_INVALID_ARG;
  *count = 0;
  if (operation_mutex == NULL ||
      xSemaphoreTake(operation_mutex, pdMS_TO_TICKS(WIFI_SCAN_LOCK_TIMEOUT_MS)) !=
          pdTRUE)
    return ESP_ERR_TIMEOUT;

  wifi_manager_status_t previous_status;
  wifi_manager_get_status(&previous_status);
  if (!wifi_manager_access_point_active() ||
      previous_status.state == WIFI_MANAGER_STATE_CONNECTING ||
      previous_status.state == WIFI_MANAGER_STATE_CONNECTED) {
    xSemaphoreGive(operation_mutex);
    return ESP_ERR_INVALID_STATE;
  }

  wifi_mode_t original_mode;
  esp_err_t err = esp_wifi_get_mode(&original_mode);
  if (err == ESP_OK && original_mode != WIFI_MODE_AP)
    err = ESP_ERR_INVALID_STATE;

  bool mode_changed = false;
  if (err == ESP_OK) {
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    mode_changed = err == ESP_OK;
  }

  wifi_ap_record_t *records = NULL;
  wifi_scan_config_t scan_config = {
      .scan_type = WIFI_SCAN_TYPE_ACTIVE,
      .scan_time = {
          .active = {
              .min = WIFI_ACTIVE_SCAN_MIN_DEFAULT_TIME,
              .max = WIFI_ACTIVE_SCAN_MAX_DEFAULT_TIME,
          },
          .passive = WIFI_PASSIVE_SCAN_DEFAULT_TIME,
      },
      .home_chan_dwell_time = WIFI_SCAN_HOME_CHANNEL_DWELL_DEFAULT_TIME,
  };
  if (err == ESP_OK)
    err = esp_wifi_scan_start(&scan_config, true);

  uint16_t record_count = 0;
  if (err == ESP_OK)
    err = esp_wifi_scan_get_ap_num(&record_count);

  if (err == ESP_OK && record_count > 0) {
    if (record_count > WIFI_SCAN_MAX_RECORDS)
      record_count = WIFI_SCAN_MAX_RECORDS;
    records = calloc(record_count, sizeof(*records));
    if (records == NULL) {
      esp_wifi_clear_ap_list();
      err = ESP_ERR_NO_MEM;
    } else {
      err = esp_wifi_scan_get_ap_records(&record_count, records);
      if (err != ESP_OK)
        esp_wifi_clear_ap_list();
    }
  } else {
    esp_wifi_clear_ap_list();
  }

  if (err == ESP_OK) {
    size_t result_capacity = capacity < WIFI_MANAGER_SCAN_MAX_RESULTS
                                 ? capacity
                                 : WIFI_MANAGER_SCAN_MAX_RESULTS;
    for (uint16_t i = 0; i < record_count; i++)
      add_scan_record(&records[i], networks, count, result_capacity);

    for (size_t i = 0; i < *count; i++) {
      for (size_t j = i + 1; j < *count; j++) {
        if (networks[j].rssi > networks[i].rssi) {
          wifi_manager_network_t temporary = networks[i];
          networks[i] = networks[j];
          networks[j] = temporary;
        }
      }
    }
  }
  free(records);

  if (mode_changed) {
    esp_err_t restore_err = esp_wifi_set_mode(original_mode);
    if (err == ESP_OK && restore_err != ESP_OK)
      err = restore_err;
  }

  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Wi-Fi scan complete: %u access points, %u unique SSIDs",
             (unsigned)record_count, (unsigned)*count);
  } else {
    ESP_LOGW(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(err));
  }

  portENTER_CRITICAL(&status_lock);
  current_state = previous_status.state;
  portEXIT_CRITICAL(&status_lock);
  xSemaphoreGive(operation_mutex);
  return err;
}