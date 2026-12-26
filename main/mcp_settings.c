#include "mcp_settings.h"

#include <ctype.h>
#include <string.h>

#ifndef MCP_SETTINGS_HOST_TEST
#include "esp_err.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define MCP_SETTINGS_NAMESPACE "mcp_service"
#define MCP_SETTINGS_KEY_MAX (MCP_SETTINGS_BEARER_KEY_LENGTH + 1U)

static mcp_settings_t current_settings;
static char current_bearer_key[MCP_SETTINGS_KEY_MAX];
static SemaphoreHandle_t settings_lock;
static bool initialized;
#endif

static bool valid_port(const char *text, size_t length)
{
  if (length == 0)
    return false;
  unsigned int port = 0;
  for (size_t i = 0; i < length; i++) {
    if (text[i] < '0' || text[i] > '9')
      return false;
    unsigned int digit = (unsigned int)(text[i] - '0');
    if (port > (65535U - digit) / 10U)
      return false;
    port = port * 10U + digit;
  }
  return port > 0;
}

static bool valid_origin(const char *origin, size_t length)
{
  static const char http[] = "http://";
  static const char https[] = "https://";
  size_t prefix_length;
  if (length > sizeof(http) - 1U &&
      memcmp(origin, http, sizeof(http) - 1U) == 0)
    prefix_length = sizeof(http) - 1U;
  else if (length > sizeof(https) - 1U &&
           memcmp(origin, https, sizeof(https) - 1U) == 0)
    prefix_length = sizeof(https) - 1U;
  else
    return false;

  const char *authority = origin + prefix_length;
  size_t authority_length = length - prefix_length;
  if (authority_length == 0)
    return false;

  size_t host_length = authority_length;
  const char *port = NULL;
  size_t port_length = 0;
  if (authority[0] == '[') {
    const char *closing = memchr(authority, ']', authority_length);
    if (closing == NULL || closing == authority + 1)
      return false;
    for (const char *current = authority + 1; current < closing; current++) {
      if (!isxdigit((unsigned char)*current) && *current != ':' &&
          *current != '.')
        return false;
    }
    size_t after_host = (size_t)(closing - authority) + 1U;
    host_length = after_host;
    if (after_host < authority_length) {
      if (authority[after_host] != ':')
        return false;
      port = authority + after_host + 1U;
      port_length = authority_length - after_host - 1U;
    }
  } else {
    const char *colon = memchr(authority, ':', authority_length);
    if (colon != NULL) {
      host_length = (size_t)(colon - authority);
      port = colon + 1;
      port_length = authority_length - host_length - 1U;
    }
    if (host_length == 0 || authority[0] == '.' ||
        authority[host_length - 1U] == '.')
      return false;
    bool previous_dot = false;
    bool label_start = true;
    for (size_t i = 0; i < host_length; i++) {
      unsigned char character = (unsigned char)authority[i];
      if (character == '.') {
        if (previous_dot || label_start || authority[i - 1U] == '-')
          return false;
        previous_dot = true;
        label_start = true;
      } else if ((character >= 'a' && character <= 'z') ||
                 (character >= 'A' && character <= 'Z') ||
                 (character >= '0' && character <= '9') ||
                 character == '-') {
        if (label_start && character == '-')
          return false;
        previous_dot = false;
        label_start = false;
      } else {
        return false;
      }
    }
    if (authority[host_length - 1U] == '-')
      return false;
  }

  if (port != NULL && !valid_port(port, port_length))
    return false;
  return true;
}

void mcp_settings_defaults(mcp_settings_t *settings)
{
  if (settings == NULL)
    return;
  memset(settings, 0, sizeof(*settings));
}

bool mcp_settings_valid(const mcp_settings_t *settings)
{
  if (settings == NULL)
    return false;
  const char *terminator = memchr(settings->allowed_origins, '\0',
                                  sizeof(settings->allowed_origins));
  if (terminator == NULL)
    return false;
  size_t length = (size_t)(terminator - settings->allowed_origins);
  if (length > MCP_SETTINGS_ALLOWED_ORIGINS_MAX)
    return false;

  size_t start = 0;
  while (start < length) {
    size_t end = start;
    while (end < length && settings->allowed_origins[end] != '\n') {
      unsigned char character = (unsigned char)settings->allowed_origins[end];
      if (character == '\r' || character == '\t' || character == ' ' ||
          character == ',')
        return false;
      end++;
    }
    if (end > start &&
        !valid_origin(settings->allowed_origins + start, end - start))
      return false;
    start = end + 1U;
  }
  return true;
}

int mcp_settings_apply(mcp_settings_t *current,
                       const mcp_settings_t *next,
                       mcp_settings_persist_fn persist, void *context)
{
  if (current == NULL || !mcp_settings_valid(next) || persist == NULL)
    return -1;
  int result = persist(context, next);
  if (result != 0)
    return result;
  *current = *next;
  return 0;
}

bool mcp_settings_origin_allowed(const mcp_settings_t *settings,
                                 const char *origin)
{
  if (origin == NULL || origin[0] == '\0')
    return true;
  if (!mcp_settings_valid(settings))
    return false;
  size_t origin_length = strlen(origin);
  size_t length = strlen(settings->allowed_origins);
  size_t start = 0;
  while (start < length) {
    size_t end = start;
    while (end < length && settings->allowed_origins[end] != '\n')
      end++;
    if (end - start == origin_length &&
        memcmp(settings->allowed_origins + start, origin, origin_length) == 0)
      return true;
    start = end + 1U;
  }
  return false;
}

int mcp_settings_generate_key(char *one_time_key, size_t key_size,
                              mcp_settings_random_fn random_bytes,
                              mcp_settings_key_persist_fn persist,
                              void *context)
{
  static const char hex[] = "0123456789abcdef";
  if (one_time_key == NULL || key_size == 0)
    return -1;
  one_time_key[0] = '\0';
  if (key_size < MCP_SETTINGS_BEARER_KEY_LENGTH + 1U ||
      random_bytes == NULL || persist == NULL)
    return -1;

  unsigned char random_key[MCP_SETTINGS_BEARER_KEY_LENGTH / 2U];
  char generated[MCP_SETTINGS_BEARER_KEY_LENGTH + 1U];
  random_bytes(context, random_key, sizeof(random_key));
  for (size_t i = 0; i < sizeof(random_key); i++) {
    generated[i * 2U] = hex[random_key[i] >> 4];
    generated[i * 2U + 1U] = hex[random_key[i] & 0x0fU];
  }
  generated[MCP_SETTINGS_BEARER_KEY_LENGTH] = '\0';
  memset(random_key, 0, sizeof(random_key));

  int result = persist(context, generated);
  if (result == 0)
    memcpy(one_time_key, generated, sizeof(generated));
  memset(generated, 0, sizeof(generated));
  return result;
}

bool mcp_settings_key_matches(const char *candidate, const char *stored_key)
{
  if (candidate == NULL || stored_key == NULL ||
      strlen(candidate) != MCP_SETTINGS_BEARER_KEY_LENGTH ||
      strlen(stored_key) != MCP_SETTINGS_BEARER_KEY_LENGTH)
    return false;
  unsigned char difference = 0;
  for (size_t i = 0; i < MCP_SETTINGS_BEARER_KEY_LENGTH; i++) {
    bool candidate_hex = (candidate[i] >= '0' && candidate[i] <= '9') ||
                         (candidate[i] >= 'a' && candidate[i] <= 'f');
    bool stored_hex = (stored_key[i] >= '0' && stored_key[i] <= '9') ||
                      (stored_key[i] >= 'a' && stored_key[i] <= 'f');
    difference |= (unsigned char)candidate[i] ^ (unsigned char)stored_key[i];
    difference |= (unsigned char)!candidate_hex;
    difference |= (unsigned char)!stored_hex;
  }
  return difference == 0;
}

#ifndef MCP_SETTINGS_HOST_TEST
static bool stored_key_valid(const char *key)
{
  if (strlen(key) != MCP_SETTINGS_BEARER_KEY_LENGTH)
    return false;
  for (size_t i = 0; i < MCP_SETTINGS_BEARER_KEY_LENGTH; i++) {
    if (!((key[i] >= '0' && key[i] <= '9') ||
          (key[i] >= 'a' && key[i] <= 'f')))
      return false;
  }
  return true;
}

static int load_settings(void)
{
  mcp_settings_defaults(&current_settings);
  current_bearer_key[0] = '\0';
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(MCP_SETTINGS_NAMESPACE, NVS_READONLY, &nvs);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return ESP_OK;
  if (err != ESP_OK)
    return err;

  uint8_t enabled = 0;
  err = nvs_get_u8(nvs, "enabled", &enabled);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    err = ESP_OK;
  else if (err == ESP_OK && enabled <= 1)
    current_settings.enabled = enabled != 0;
  else if (err == ESP_OK)
    err = ESP_ERR_INVALID_STATE;

  size_t origins_size = sizeof(current_settings.allowed_origins);
  if (err == ESP_OK) {
    esp_err_t origins_err = nvs_get_str(nvs, "origins",
                                        current_settings.allowed_origins,
                                        &origins_size);
    if (origins_err != ESP_OK && origins_err != ESP_ERR_NVS_NOT_FOUND)
      err = origins_err;
  }

  size_t key_size = sizeof(current_bearer_key);
  if (err == ESP_OK) {
    esp_err_t key_err = nvs_get_str(nvs, "bearer", current_bearer_key,
                                    &key_size);
    if (key_err == ESP_ERR_NVS_NOT_FOUND ||
        (key_err == ESP_OK && !stored_key_valid(current_bearer_key)))
      current_bearer_key[0] = '\0';
    else if (key_err != ESP_OK)
      err = key_err;
  }
  nvs_close(nvs);

  if (err == ESP_OK && !mcp_settings_valid(&current_settings)) {
    bool enabled_setting = current_settings.enabled;
    mcp_settings_defaults(&current_settings);
    current_settings.enabled = enabled_setting;
  }
  if (err == ESP_ERR_NVS_TYPE_MISMATCH || err == ESP_ERR_INVALID_STATE)
    return ESP_OK;
  if (err == ESP_OK)
    current_settings.key_configured = current_bearer_key[0] != '\0';
  return err;
}

static int persist_settings(void *context, const mcp_settings_t *settings)
{
  (void)context;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(MCP_SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u8(nvs, "enabled", settings->enabled ? 1U : 0U);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "origins", settings->allowed_origins);
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  return err;
}

static void fill_random_bytes(void *context, unsigned char *bytes,
                              size_t length)
{
  (void)context;
  esp_fill_random(bytes, length);
}

static int persist_bearer_key(void *context, const char *key)
{
  (void)context;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(MCP_SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  err = nvs_set_str(nvs, "bearer", key);
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  return err;
}

int mcp_settings_init(void)
{
  if (initialized)
    return ESP_OK;
  settings_lock = xSemaphoreCreateMutex();
  if (settings_lock == NULL)
    return ESP_ERR_NO_MEM;
  int err = load_settings();
  if (err != ESP_OK) {
    vSemaphoreDelete(settings_lock);
    settings_lock = NULL;
    return err;
  }
  initialized = true;
  return ESP_OK;
}

int mcp_settings_get(mcp_settings_t *settings)
{
  if (!initialized || settings == NULL)
    return ESP_ERR_INVALID_STATE;
  xSemaphoreTake(settings_lock, portMAX_DELAY);
  *settings = current_settings;
  settings->key_configured = current_bearer_key[0] != '\0';
  xSemaphoreGive(settings_lock);
  return ESP_OK;
}

int mcp_settings_set(const mcp_settings_t *settings)
{
  if (!initialized || !mcp_settings_valid(settings))
    return ESP_ERR_INVALID_ARG;
  xSemaphoreTake(settings_lock, portMAX_DELAY);
  mcp_settings_t next = *settings;
  next.key_configured = current_bearer_key[0] != '\0';
  int err = mcp_settings_apply(&current_settings, &next, persist_settings,
                               NULL);
  xSemaphoreGive(settings_lock);
  return err;
}

int mcp_settings_rotate_key(char *one_time_key, size_t key_size)
{
  if (!initialized || one_time_key == NULL)
    return ESP_ERR_INVALID_STATE;
  xSemaphoreTake(settings_lock, portMAX_DELAY);
  int err = mcp_settings_generate_key(one_time_key, key_size,
                                      fill_random_bytes, persist_bearer_key,
                                      NULL);
  if (err == ESP_OK) {
    memcpy(current_bearer_key, one_time_key,
           MCP_SETTINGS_BEARER_KEY_LENGTH + 1U);
    current_settings.key_configured = true;
  }
  xSemaphoreGive(settings_lock);
  return err;
}

bool mcp_settings_authorize_key(const char *candidate)
{
  if (!initialized || candidate == NULL)
    return false;
  xSemaphoreTake(settings_lock, portMAX_DELAY);
  bool valid = current_bearer_key[0] != '\0' &&
               mcp_settings_key_matches(candidate, current_bearer_key);
  xSemaphoreGive(settings_lock);
  return valid;
}
#endif