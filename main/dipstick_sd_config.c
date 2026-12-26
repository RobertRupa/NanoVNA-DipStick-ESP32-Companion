#include "dipstick_sd_config.h"

#include <string.h>

#include "wifi_config.h"

#define CONFIG_LINE_MAX 128U

typedef enum {
  CONFIG_SECTION_NONE,
  CONFIG_SECTION_WIFI,
  CONFIG_SECTION_SERIAL,
} config_section_t;

static char *trim(char *text)
{
  while (*text == ' ' || *text == '\t')
    text++;
  size_t length = strlen(text);
  while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t'))
    text[--length] = '\0';
  return text;
}

static bool supported_uart_baud(uint32_t baud)
{
  static const uint32_t rates[] = {9600, 19200, 38400, 57600, 115200};
  for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
    if (rates[i] == baud)
      return true;
  return false;
}

static bool parse_decimal_u32(const char *text, uint32_t *value)
{
  if (text == NULL || *text == '\0' || value == NULL)
    return false;
  uint32_t parsed = 0;
  for (const char *current = text; *current != '\0'; current++) {
    if (*current < '0' || *current > '9')
      return false;
    uint32_t digit = (uint32_t)(*current - '0');
    if (parsed > (UINT32_MAX - digit) / 10U)
      return false;
    parsed = parsed * 10U + digit;
  }
  *value = parsed;
  return true;
}

static bool copy_value(char *destination, size_t capacity, const char *value,
                       bool allow_empty)
{
  size_t length = strlen(value);
  if (capacity == 0 || length >= capacity || (!allow_empty && length == 0))
    return false;
  memcpy(destination, value, length + 1);
  return true;
}

static bool parse_line(char *line, config_section_t *section,
                       dipstick_sd_config_t *config, bool *have_ssid,
                       bool *have_password)
{
  char *text = trim(line);
  if (*text == '\0' || *text == '#' || *text == ';')
    return true;
  if (*text == '[') {
    size_t length = strlen(text);
    if (length < 3 || text[length - 1] != ']')
      return false;
    text[length - 1] = '\0';
    const char *name = text + 1;
    if (strcmp(name, "wifi") == 0)
      *section = CONFIG_SECTION_WIFI;
    else if (strcmp(name, "serial") == 0)
      *section = CONFIG_SECTION_SERIAL;
    else
      return false;
    return true;
  }

  char *equals = strchr(text, '=');
  if (equals == NULL || *section == CONFIG_SECTION_NONE)
    return false;
  *equals = '\0';
  char *key = trim(text);
  char *value = trim(equals + 1);
  if (*section == CONFIG_SECTION_WIFI && strcmp(key, "ssid") == 0) {
    if (*have_ssid || !copy_value(config->ssid, sizeof(config->ssid), value,
                                  false))
      return false;
    *have_ssid = true;
    return true;
  }
  if (*section == CONFIG_SECTION_WIFI && strcmp(key, "password") == 0) {
    if (*have_password || !copy_value(config->password,
                                      sizeof(config->password), value, true))
      return false;
    *have_password = true;
    return true;
  }
  if (*section == CONFIG_SECTION_SERIAL && strcmp(key, "uart_baud") == 0) {
    uint32_t baud;
    if (config->have_uart_baud || !parse_decimal_u32(value, &baud) ||
        !supported_uart_baud(baud))
      return false;
    config->uart_baud = baud;
    config->have_uart_baud = true;
    return true;
  }
  return false;
}

bool dipstick_sd_config_parse(const uint8_t *data, size_t length,
                              dipstick_sd_config_t *config)
{
  if (data == NULL || config == NULL || length == 0 ||
      length > DIPSTICK_SD_CONFIG_MAX_BYTES)
    return false;

  memset(config, 0, sizeof(*config));
  config_section_t section = CONFIG_SECTION_NONE;
  bool have_ssid = false, have_password = false;
  char line[CONFIG_LINE_MAX];
  size_t line_length = 0;

  for (size_t i = 0; i <= length; i++) {
    char ch = i == length ? '\n' : (char)data[i];
    if (ch == '\0' || (ch == '\r' &&
        (i + 1 >= length || data[i + 1] != '\n')))
      return false;
    if (ch == '\r')
      continue;
    if (ch == '\n') {
      line[line_length] = '\0';
      if (!parse_line(line, &section, config, &have_ssid, &have_password))
        return false;
      line_length = 0;
      continue;
    }
    if ((unsigned char)ch < 0x20 && ch != '\t')
      return false;
    if (line_length + 1 >= sizeof(line))
      return false;
    line[line_length++] = ch;
  }

  if (have_ssid != have_password)
    return false;
  if (have_ssid) {
    if (!wifi_credentials_valid(config->ssid, config->password))
      return false;
    config->have_wifi = true;
  }
  return config->have_wifi || config->have_uart_baud;
}