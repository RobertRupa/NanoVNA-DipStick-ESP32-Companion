#include "command_validation.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COMMAND_LINE_MAX 64
#define SCAN_POINTS_MAX 201
#define FREQUENCY_MAX 3000000000UL
#define DIAGNOSTIC_COMMAND_TIMEOUT_MS 5000U
#define LONG_COMMAND_TIMEOUT_MS 180000U
#define SD_COMMAND_TIMEOUT_MS 30000U

static bool valid_sd_filename(const char *filename)
{
  size_t length = strlen(filename);
  if (length == 0 || length > 48 || strcmp(filename, ".") == 0 ||
      strcmp(filename, "..") == 0)
    return false;
  for (const char *p = filename; *p; p++)
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
          (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-'))
      return false;
  return true;
}

static bool is_config_field(const char *field)
{
  static const char *const fields[] = {
    "theme", "brightness", "screen", "jog", "reference", "region",
    "generator", "connection", "serial_speed"
  };
  for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
    if (strcmp(field, fields[i]) == 0)
      return true;
  return false;
}

static bool is_sd_filename(const char *name)
{
  size_t length = strlen(name);
  if (length == 0 || length > 48 || strcmp(name, ".") == 0 ||
      strcmp(name, "..") == 0)
    return false;
  for (const unsigned char *p = (const unsigned char *)name; *p; p++)
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
          (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.'))
      return false;
  return true;
}

static bool is_diagnostic_command(const char *command)
{
  return strcmp(command, "help") == 0 || strcmp(command, "info") == 0 ||
         strcmp(command, "version") == 0 ||
         strcmp(command, "frequencies") == 0 ||
         strcmp(command, "dtapi caps") == 0;
}

uint32_t dipstick_command_timeout_ms(const char *command,
                                     uint32_t configured_timeout_ms)
{
  if (command == NULL || configured_timeout_ms == 0)
    return configured_timeout_ms;
  if (strncmp(command, "dtapi chart ", 12) == 0 ||
      strncmp(command, "dtapi filter ", 13) == 0 ||
      strcmp(command, "dtapi choke") == 0)
    return configured_timeout_ms > LONG_COMMAND_TIMEOUT_MS ?
           configured_timeout_ms : LONG_COMMAND_TIMEOUT_MS;
  if (strncmp(command, "dtapi sd ", 9) == 0)
    return configured_timeout_ms > SD_COMMAND_TIMEOUT_MS ?
           configured_timeout_ms : SD_COMMAND_TIMEOUT_MS;
  if (is_diagnostic_command(command) &&
      configured_timeout_ms > DIAGNOSTIC_COMMAND_TIMEOUT_MS)
    return DIAGNOSTIC_COMMAND_TIMEOUT_MS;
  return configured_timeout_ms;
}

static bool parse_uint(const char *value, unsigned long *result)
{
  if (*value == '\0')
    return false;
  for (const char *p = value; *p; p++)
    if (*p < '0' || *p > '9')
      return false;

  errno = 0;
  unsigned long parsed = strtoul(value, NULL, 10);
  if (errno == ERANGE)
    return false;
  *result = parsed;
  return true;
}

static bool parse_sweep_range(char **args, size_t count, size_t first)
{
  unsigned long start, stop, points;
  return count == first + 3 && parse_uint(args[first], &start) &&
         parse_uint(args[first + 1], &stop) &&
         parse_uint(args[first + 2], &points) && start >= 50000 &&
         stop > start && stop <= FREQUENCY_MAX && points >= 2 &&
         points <= SCAN_POINTS_MAX;
}

bool dipstick_command_is_allowed(const char *command)
{
  if (command == NULL)
    return false;

  size_t length = strlen(command);
  if (length == 0 || length >= COMMAND_LINE_MAX)
    return false;

  char line[COMMAND_LINE_MAX];
  memcpy(line, command, length + 1);
  for (size_t i = 0; i < length; i++) {
    char ch = line[i];
    if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
          (ch >= '0' && ch <= '9') || ch == ' ' || ch == '_' ||
          ch == '.' || ch == '-'))
      return false;
  }

  char *args[6];
  size_t count = 0;
  char *p = line;
  while (*p) {
    while (*p == ' ')
      p++;
    if (*p == '\0')
      break;
    if (count == sizeof(args) / sizeof(args[0]))
      return false;
    args[count++] = p;
    while (*p && *p != ' ')
      p++;
    if (*p)
      *p++ = '\0';
  }

  if (count == 0)
    return false;

  if (strcmp(args[0], "help") == 0 || strcmp(args[0], "info") == 0 ||
      strcmp(args[0], "version") == 0 || strcmp(args[0], "frequencies") == 0 ||
      strcmp(args[0], "pause") == 0 || strcmp(args[0], "resume") == 0)
    return count == 1;

  if (strcmp(args[0], "freq") == 0) {
    unsigned long frequency;
    return count == 2 && parse_uint(args[1], &frequency) &&
           frequency >= 50000 && frequency <= FREQUENCY_MAX;
  }

  if (strcmp(args[0], "data") == 0) {
    unsigned long array;
    return count == 1 || (count == 2 && parse_uint(args[1], &array) && array <= 1);
  }

  if (strcmp(args[0], "scan") == 0) {
    unsigned long start, stop, points, mask;
    return count == 5 && parse_uint(args[1], &start) &&
           parse_uint(args[2], &stop) && parse_uint(args[3], &points) &&
           parse_uint(args[4], &mask) && start >= 50000 && stop > start &&
           stop <= FREQUENCY_MAX && points >= 2 && points <= SCAN_POINTS_MAX &&
           mask == 7;
  }

  if (strcmp(args[0], "dtapi") == 0) {
    if (count == 2 && strcmp(args[1], "caps") == 0)
      return true;
    if (count == 2 && strcmp(args[1], "config") == 0)
      return true;
    if (count == 5 && strcmp(args[1], "config") == 0 &&
        strcmp(args[2], "set") == 0) {
      unsigned long value;
      return is_config_field(args[3]) && parse_uint(args[4], &value) &&
             value <= UINT32_MAX;
    }
    if (count == 5 && strcmp(args[1], "scan") == 0) {
      unsigned long start, stop, points;
      return parse_uint(args[2], &start) && parse_uint(args[3], &stop) &&
             parse_uint(args[4], &points) && start >= 50000 && stop > start &&
             stop <= FREQUENCY_MAX && points >= 2 && points <= SCAN_POINTS_MAX;
    }
    if (count == 6 && strcmp(args[1], "chart") == 0) {
      if (!parse_sweep_range(args, count, 3))
        return false;
      return strcmp(args[2], "swr") == 0 || strcmp(args[2], "smith") == 0 ||
             strcmp(args[2], "rx") == 0 || strcmp(args[2], "loss") == 0;
    }
    if (count == 5 && strcmp(args[1], "filter") == 0)
      return parse_sweep_range(args, count, 2);
    if (count == 2 && strcmp(args[1], "choke") == 0)
      return true;
    if (count == 3 && strcmp(args[1], "sd") == 0 &&
        strcmp(args[2], "list") == 0)
      return true;
    if (count == 3 && strcmp(args[1], "sd") == 0 &&
        strcmp(args[2], "info") == 0)
      return true;
    if (count == 4 && strcmp(args[1], "sd") == 0 &&
        strcmp(args[2], "read") == 0 && valid_sd_filename(args[3]))
      return true;
    if (count == 3 && strcmp(args[1], "sd") == 0 &&
        strcmp(args[2], "list") == 0)
      return true;
    if (count == 4 && strcmp(args[1], "sd") == 0 &&
        strcmp(args[2], "read") == 0)
      return is_sd_filename(args[3]);
    if (count == 3 && strcmp(args[1], "tune") == 0) {
      unsigned long frequency;
      return parse_uint(args[2], &frequency) && frequency >= 50000 &&
             frequency <= FREQUENCY_MAX;
    }
    if (count == 5 && strcmp(args[1], "select") == 0) {
      unsigned long band, region, mode;
      return parse_uint(args[2], &band) && band < 32 &&
             parse_uint(args[3], &region) && region >= 1 && region <= 3 &&
             parse_uint(args[4], &mode) && mode < 8;
    }
    if (count == 2 && strcmp(args[1], "cable") == 0)
      return true;
    if (count == 3 && strcmp(args[1], "coax") == 0 &&
        (strcmp(args[2], "open") == 0 || strcmp(args[2], "short") == 0))
      return true;
    if (count == 3 && strcmp(args[1], "cal") == 0 &&
        (strcmp(args[2], "status") == 0 || strcmp(args[2], "abort") == 0 ||
         strcmp(args[2], "open") == 0 || strcmp(args[2], "short") == 0 ||
         strcmp(args[2], "load") == 0))
      return true;
    if (count == 4 && strcmp(args[1], "cal") == 0 && strcmp(args[2], "begin") == 0) {
      unsigned long range;
      return parse_uint(args[3], &range) && range < 4;
    }
    if (count == 3 && strcmp(args[1], "results") == 0 &&
        (strcmp(args[2], "list") == 0 || strcmp(args[2], "save") == 0))
      return true;
    if (count == 4 && strcmp(args[1], "results") == 0 &&
        (strcmp(args[2], "get") == 0 || strcmp(args[2], "delete") == 0)) {
      unsigned long sequence;
      return parse_uint(args[3], &sequence) && sequence > 0 && sequence <= UINT16_MAX;
    }
  }

  return false;
}
