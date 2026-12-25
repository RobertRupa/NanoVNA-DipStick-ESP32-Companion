#include "wifi_config.h"

#include <string.h>

#define WIFI_CONFIG_SSID_MAX_LENGTH 32
#define WIFI_CONFIG_PASSWORD_MAX_LENGTH 63

bool wifi_credentials_valid(const char *ssid, const char *password)
{
  if (ssid == NULL || password == NULL)
    return false;

  size_t ssid_length = strlen(ssid);
  size_t password_length = strlen(password);
  if (ssid_length == 0 || ssid_length > WIFI_CONFIG_SSID_MAX_LENGTH ||
      password_length > WIFI_CONFIG_PASSWORD_MAX_LENGTH ||
      (password_length > 0 && password_length < 8))
    return false;

  for (size_t i = 0; i < ssid_length; i++) {
    unsigned char c = (unsigned char)ssid[i];
    if (c < 0x20 || c == 0x7f)
      return false;
  }
  for (size_t i = 0; i < password_length; i++) {
    unsigned char c = (unsigned char)password[i];
    if (c < 0x20 || c == 0x7f)
      return false;
  }
  return true;
}

bool wifi_connect_retry_allowed(uint8_t retries, uint8_t retry_limit,
                                bool terminal_failure)
{
  return !terminal_failure && retries < retry_limit;
}

wifi_config_apply_result_t wifi_config_apply(
    const char *ssid, const char *password,
    wifi_config_operation_fn connect, wifi_config_operation_fn store,
    void *context, int *operation_error)
{
  if (operation_error != NULL)
    *operation_error = 0;
  if (!wifi_credentials_valid(ssid, password) || connect == NULL ||
      store == NULL)
    return WIFI_CONFIG_APPLY_INVALID;

  int err = connect(context, ssid, password);
  if (err != 0) {
    if (operation_error != NULL)
      *operation_error = err;
    return WIFI_CONFIG_APPLY_CONNECT_FAILED;
  }

  err = store(context, ssid, password);
  if (err != 0) {
    if (operation_error != NULL)
      *operation_error = err;
    return WIFI_CONFIG_APPLY_STORE_FAILED;
  }
  return WIFI_CONFIG_APPLY_OK;
}

int wifi_config_forget(wifi_config_erase_fn erase,
                       wifi_config_commit_fn commit, void *context,
                       int not_found_error)
{
  if (erase == NULL || commit == NULL)
    return -1;

  int ssid_error = erase(context, "ssid");
  int password_error = erase(context, "password");
  if (ssid_error != 0 && ssid_error != not_found_error)
    return ssid_error;
  if (password_error != 0 && password_error != not_found_error)
    return password_error;
  return commit(context);
}