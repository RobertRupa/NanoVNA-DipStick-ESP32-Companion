#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef int (*wifi_config_operation_fn)(void *context, const char *ssid,
                                        const char *password);
typedef int (*wifi_config_erase_fn)(void *context, const char *key);
typedef int (*wifi_config_commit_fn)(void *context);

typedef enum {
  WIFI_CONFIG_APPLY_OK,
  WIFI_CONFIG_APPLY_INVALID,
  WIFI_CONFIG_APPLY_CONNECT_FAILED,
  WIFI_CONFIG_APPLY_STORE_FAILED,
} wifi_config_apply_result_t;

bool wifi_credentials_valid(const char *ssid, const char *password);
bool wifi_connect_retry_allowed(uint8_t retries, uint8_t retry_limit,
                                bool terminal_failure);
wifi_config_apply_result_t wifi_config_apply(
    const char *ssid, const char *password,
    wifi_config_operation_fn connect, wifi_config_operation_fn store,
    void *context, int *operation_error);
int wifi_config_forget(wifi_config_erase_fn erase,
                       wifi_config_commit_fn commit, void *context,
                       int not_found_error);