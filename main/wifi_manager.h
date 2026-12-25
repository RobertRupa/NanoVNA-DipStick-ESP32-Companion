#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define WIFI_MANAGER_SSID_MAX_LENGTH 32
#define WIFI_MANAGER_PASSWORD_MAX_LENGTH 63
#define WIFI_MANAGER_IP_LENGTH 16
#define WIFI_MANAGER_MODE_LENGTH 8
#define WIFI_MANAGER_HOSTNAME "dipstick"
#define WIFI_MANAGER_SCAN_MAX_RESULTS 20

typedef enum {
  WIFI_MANAGER_STATE_AP,
  WIFI_MANAGER_STATE_CONNECTING,
  WIFI_MANAGER_STATE_CONNECTED,
  WIFI_MANAGER_STATE_DISCONNECTED,
} wifi_manager_state_t;

typedef struct {
  wifi_manager_state_t state;
  bool configured;
  char ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
  char ip[WIFI_MANAGER_IP_LENGTH];
  char mode[WIFI_MANAGER_MODE_LENGTH];
  char connected_ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
  char webgui_ip[WIFI_MANAGER_IP_LENGTH];
  int8_t rssi;
  bool station_connected;
} wifi_manager_status_t;

typedef struct {
  char ssid[WIFI_MANAGER_SSID_MAX_LENGTH + 1];
  int8_t rssi;
  char security[24];
} wifi_manager_network_t;

esp_err_t wifi_manager_init(void);
esp_err_t wifi_manager_connect(const char *ssid, const char *password);
void wifi_manager_complete_connect_response(void);
esp_err_t wifi_manager_forget(void);
void wifi_manager_complete_forget_response(void);
void wifi_manager_get_status(wifi_manager_status_t *status);
bool wifi_manager_access_point_active(void);
esp_err_t wifi_manager_scan(wifi_manager_network_t *networks,
                            size_t capacity, size_t *count);