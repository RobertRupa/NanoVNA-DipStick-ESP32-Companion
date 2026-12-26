#include "dipstick_service.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "command_validation.h"

#define H4_RESPONSE_MAX 16384
#define H4_COMMAND_MAX 64
#define H4_FREQUENCY_MIN 50000U
#define H4_FREQUENCY_MAX 3000000000U
#define H4_SCAN_POINTS_MAX 201U
#define H4_CAL_SLOTS_MAX 7
#define CAL_RANGE_COUNT 4
#define H4_LONG_COMMAND_TIMEOUT_MS 180000U
#define H4_SD_COMMAND_TIMEOUT_MS 30000U

static dipstick_transport_fn service_transport;
static void *service_context;
static uint32_t service_timeout_ms;

static void strip_command_echo(char *response)
{
  if (response == NULL || strncmp(response, "dtapi ", 6) != 0)
    return;
  char *end = strpbrk(response, "\r\n");
  if (end == NULL)
    return;
  while (*end == '\r' || *end == '\n')
    end++;
  memmove(response, end, strlen(end) + 1);
}

void dipstick_service_init(dipstick_transport_fn transport, void *context,
                           uint32_t timeout_ms)
{
  service_transport = transport;
  service_context = context;
  service_timeout_ms = timeout_ms;
}

static int transport_result(int result)
{
  if (result == 0)
    return DIPSTICK_OK;
  if (result == DIPSTICK_ERR_TIMEOUT)
    return DIPSTICK_ERR_TIMEOUT;
  if (result == DIPSTICK_ERR_OVERFLOW)
    return DIPSTICK_ERR_OVERFLOW;
  return DIPSTICK_ERR_TRANSPORT;
}

static int execute_command_timeout(const char *command, char **response_out,
                                   uint32_t timeout_ms)
{
  if (service_transport == NULL || command == NULL || response_out == NULL)
    return DIPSTICK_ERR_TRANSPORT;

  char *response = malloc(H4_RESPONSE_MAX);
  if (response == NULL)
    return DIPSTICK_ERR_OVERFLOW;
  response[0] = '\0';
  int result = transport_result(service_transport(service_context, command,
                                                   response, H4_RESPONSE_MAX,
                                                   timeout_ms));
  if (result != DIPSTICK_OK) {
    free(response);
    return result;
  }

  size_t command_length = strlen(command);
  if (strncmp(response, command, command_length) == 0 &&
      (response[command_length] == '\r' || response[command_length] == '\n'))
    strip_command_echo(response);
  *response_out = response;
  return DIPSTICK_OK;
}

static int execute_command(const char *command, char **response_out)
{
  return execute_command_timeout(command, response_out, service_timeout_ms);
}

static int execute_long_command(const char *command, char **response_out)
{
  uint32_t timeout_ms = service_timeout_ms;
  if (timeout_ms < H4_LONG_COMMAND_TIMEOUT_MS)
    timeout_ms = H4_LONG_COMMAND_TIMEOUT_MS;
  return execute_command_timeout(command, response_out, timeout_ms);
}

static char *next_line(char **cursor)
{
  if (cursor == NULL || *cursor == NULL)
    return NULL;
  char *line = *cursor;
  while (*line == '\r' || *line == '\n')
    line++;
  if (*line == '\0') {
    *cursor = line;
    return NULL;
  }
  char *end = strpbrk(line, "\r\n");
  if (end != NULL) {
    *end = '\0';
    *cursor = end + 1;
  } else {
    *cursor = line + strlen(line);
  }
  return line;
}

static int split_fields(char *line, char **fields, size_t capacity)
{
  if (line == NULL || fields == NULL || capacity == 0)
    return -1;
  size_t count = 0;
  fields[count++] = line;
  for (char *p = line; *p; p++) {
    if (*p != ',')
      continue;
    if (count == capacity)
      return -1;
    *p = '\0';
    fields[count++] = p + 1;
  }
  return (int)count;
}

static bool parse_u32(const char *text, uint32_t *value)
{
  if (text == NULL || *text == '\0' || value == NULL)
    return false;
  for (const char *p = text; *p; p++)
    if (*p < '0' || *p > '9')
      return false;
  errno = 0;
  unsigned long long parsed = strtoull(text, NULL, 10);
  if (errno == ERANGE || parsed > UINT32_MAX)
    return false;
  *value = (uint32_t)parsed;
  return true;
}

static bool parse_i32(const char *text, int32_t *value)
{
  if (text == NULL || *text == '\0' || value == NULL)
    return false;
  errno = 0;
  char *end = NULL;
  long long parsed = strtoll(text, &end, 10);
  if (errno == ERANGE || end == text || *end != '\0' ||
      parsed < INT32_MIN || parsed > INT32_MAX)
    return false;
  *value = (int32_t)parsed;
  return true;
}

static bool parse_u16(const char *text, uint16_t *value)
{
  uint32_t parsed;
  if (!parse_u32(text, &parsed) || parsed > UINT16_MAX)
    return false;
  *value = (uint16_t)parsed;
  return true;
}

static bool parse_i16(const char *text, int16_t *value)
{
  int32_t parsed;
  if (!parse_i32(text, &parsed) || parsed < INT16_MIN || parsed > INT16_MAX)
    return false;
  *value = (int16_t)parsed;
  return true;
}

static bool copy_field(char *destination, size_t capacity, const char *source)
{
  size_t length = source == NULL ? 0 : strlen(source);
  if (capacity == 0 || length == 0 || length >= capacity)
    return false;
  memcpy(destination, source, length + 1);
  return true;
}

static int protocol_start(char **cursor, const char *expected)
{
  char *line = next_line(cursor);
  if (line == NULL)
    return DIPSTICK_ERR_PROTOCOL;
  if (strncmp(line, "DTAPI/1 ERR ", 12) == 0) {
    if (strcmp(line + 12, "NOT_FOUND") == 0)
      return DIPSTICK_ERR_NOT_FOUND;
    if (strcmp(line + 12, "NO_RESULT") == 0)
      return DIPSTICK_ERR_NO_RESULT;
    if (strcmp(line + 12, "ARG") == 0 || strcmp(line + 12, "RANGE") == 0 ||
        strcmp(line + 12, "STATE") == 0)
      return DIPSTICK_ERR_INVALID;
    return DIPSTICK_ERR_PROTOCOL;
  }
  char header[40];
  int length = snprintf(header, sizeof(header), "DTAPI/1 %s", expected);
  return length > 0 && (size_t)length < sizeof(header) && strcmp(line, header) == 0 ?
         DIPSTICK_OK : DIPSTICK_ERR_PROTOCOL;
}

static int protocol_end(char **cursor)
{
  return next_line(cursor) == NULL ? DIPSTICK_OK : DIPSTICK_ERR_PROTOCOL;
}

static bool is_end(char *line)
{
  return line != NULL && strcmp(line, "END") == 0;
}

static bool label_has_id(const dipstick_label_t *labels, size_t count, int id)
{
  for (size_t i = 0; i < count; i++)
    if (labels[i].id == id)
      return true;
  return false;
}

static bool band_id_seen(const dipstick_capabilities_t *caps, uint32_t id)
{
  for (size_t i = 0; i < caps->band_count; i++)
    if (caps->bands[i].id == id)
      return true;
  return false;
}

static bool label_id_seen(const dipstick_label_t *labels, size_t count, uint32_t id)
{
  for (size_t i = 0; i < count; i++)
    if (labels[i].id == id)
      return true;
  return false;
}

static uint32_t capability_feature_bit(const char *name)
{
  if (strcmp(name, "scan") == 0) return DIPSTICK_FEATURE_SCAN;
  if (strcmp(name, "tune") == 0) return DIPSTICK_FEATURE_TUNE;
  if (strcmp(name, "calibration") == 0) return DIPSTICK_FEATURE_CALIBRATION;
  if (strcmp(name, "cable") == 0) return DIPSTICK_FEATURE_CABLE;
  if (strcmp(name, "coax") == 0) return DIPSTICK_FEATURE_COAX;
  if (strcmp(name, "results") == 0) return DIPSTICK_FEATURE_RESULTS;
  if (strcmp(name, "config") == 0) return DIPSTICK_FEATURE_CONFIG;
  if (strcmp(name, "chart") == 0) return DIPSTICK_FEATURE_CHART;
  if (strcmp(name, "advanced") == 0) return DIPSTICK_FEATURE_ADVANCED;
  if (strcmp(name, "loss") == 0) return DIPSTICK_FEATURE_LOSS;
  if (strcmp(name, "filter") == 0) return DIPSTICK_FEATURE_FILTER;
  if (strcmp(name, "choke") == 0) return DIPSTICK_FEATURE_CHOKE;
  if (strcmp(name, "sd_files") == 0) return DIPSTICK_FEATURE_SD_FILES;
  if (strcmp(name, "sd_info") == 0) return DIPSTICK_FEATURE_SD_INFO;
  return 0;
}

static bool advanced_id_seen(const dipstick_capabilities_t *caps, const char *id)
{
  for (size_t i = 0; i < caps->advanced_count; i++)
    if (strcmp(caps->advanced[i].id, id) == 0)
      return true;
  return false;
}

static int parse_caps_copy(char *response, dipstick_capabilities_t *caps)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "CAPS");
  if (status != DIPSTICK_OK)
    return status;
  memset(caps, 0, sizeof(*caps));
  caps->band_id = -1;
  caps->region_id = -1;
  caps->mode_id = -1;
  caps->features = DIPSTICK_FEATURE_LEGACY;
  bool have_state = false, have_features = false, have_name = false, ended = false;
  char *line;
  while ((line = next_line(&cursor)) != NULL) {
    if (is_end(line)) { ended = true; break; }
    char *fields[16];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    if (count < 0)
      return DIPSTICK_ERR_PROTOCOL;
    if (strcmp(fields[0], "S") == 0) {
      int32_t band, region, mode;
      uint32_t calibration_state;
      if (count != 9 || have_state || !parse_i32(fields[1], &band) || band < -1 || band >= DIPSTICK_MAX_BANDS ||
          !parse_i32(fields[2], &region) || region < 0 || region > UINT8_MAX ||
          !parse_i32(fields[3], &mode) || mode < 0 || mode >= DIPSTICK_MAX_MODES ||
          !parse_u32(fields[4], &caps->target_hz) || !parse_u32(fields[5], &calibration_state) ||
          calibration_state > 2 || !parse_u16(fields[6], &caps->calibration_flags) ||
          !parse_u32(fields[7], &caps->calibration_start_hz) ||
          !parse_u32(fields[8], &caps->calibration_stop_hz))
        return DIPSTICK_ERR_PROTOCOL;
      caps->band_id = (int8_t)band;
      caps->region_id = (int8_t)region;
      caps->mode_id = (int8_t)mode;
      caps->calibration_state = (uint8_t)calibration_state;
      have_state = true;
    } else if (strcmp(fields[0], "B") == 0) {
      uint32_t id, low, high;
      int16_t slot;
      if (count != 6 || caps->band_count == DIPSTICK_MAX_BANDS ||
          !parse_u32(fields[1], &id) || id >= DIPSTICK_MAX_BANDS || band_id_seen(caps, id) ||
          !parse_u32(fields[2], &low) || !parse_u32(fields[3], &high) ||
          low < H4_FREQUENCY_MIN || high <= low || high > H4_FREQUENCY_MAX ||
          !parse_i16(fields[4], &slot) || slot < -1 || slot >= H4_CAL_SLOTS_MAX ||
          !copy_field(caps->bands[caps->band_count].name,
                      sizeof(caps->bands[caps->band_count].name), fields[5]))
        return DIPSTICK_ERR_PROTOCOL;
      dipstick_band_t *band = &caps->bands[caps->band_count++];
      band->id = (uint8_t)id;
      band->low_hz = low;
      band->high_hz = high;
      band->calibration_slot = (int8_t)slot;
    } else if (strcmp(fields[0], "M") == 0) {
      uint32_t id;
      if (count != 3 || caps->mode_count == DIPSTICK_MAX_MODES ||
          !parse_u32(fields[1], &id) || id >= DIPSTICK_MAX_MODES ||
          label_id_seen(caps->modes, caps->mode_count, id) ||
          !copy_field(caps->modes[caps->mode_count].name,
                      sizeof(caps->modes[caps->mode_count].name), fields[2]))
        return DIPSTICK_ERR_PROTOCOL;
      caps->modes[caps->mode_count].id = (uint8_t)id;
      caps->mode_count++;
    } else if (strcmp(fields[0], "R") == 0) {
      uint32_t id;
      if (count != 3 || caps->region_count == DIPSTICK_MAX_REGIONS ||
          !parse_u32(fields[1], &id) || id < 1 || id > 3 ||
          label_id_seen(caps->regions, caps->region_count, id) ||
          !copy_field(caps->regions[caps->region_count].name,
                      sizeof(caps->regions[caps->region_count].name), fields[2]))
        return DIPSTICK_ERR_PROTOCOL;
      caps->regions[caps->region_count].id = (uint8_t)id;
      caps->region_count++;
    } else if (strcmp(fields[0], "F") == 0) {
      if (count < 2 || have_features)
        return DIPSTICK_ERR_PROTOCOL;
      uint32_t features = 0;
      for (int i = 1; i < count; i++) {
        if (fields[i][0] == '\0')
          return DIPSTICK_ERR_PROTOCOL;
        uint32_t feature = capability_feature_bit(fields[i]);
        if (feature != 0 && (features & feature) != 0)
          return DIPSTICK_ERR_PROTOCOL;
        features |= feature;
      }
      caps->features = features;
      have_features = true;
    } else if (strcmp(fields[0], "N") == 0) {
      if (count != 2 || have_name ||
          !copy_field(caps->name, sizeof(caps->name), fields[1]))
        return DIPSTICK_ERR_PROTOCOL;
      have_name = true;
    } else if (strcmp(fields[0], "A") == 0) {
      if (count != 3 || caps->advanced_count == DIPSTICK_MAX_ADVANCED ||
          advanced_id_seen(caps, fields[1]) ||
          !copy_field(caps->advanced[caps->advanced_count].id,
                      sizeof(caps->advanced[caps->advanced_count].id), fields[1]) ||
          !copy_field(caps->advanced[caps->advanced_count].name,
                      sizeof(caps->advanced[caps->advanced_count].name), fields[2]))
        return DIPSTICK_ERR_PROTOCOL;
      caps->advanced_count++;
    } else {
      return DIPSTICK_ERR_PROTOCOL;
    }
  }
  if (!ended || protocol_end(&cursor) != DIPSTICK_OK || !have_state ||
      caps->band_count == 0 || caps->mode_count == 0 ||
      caps->region_count != DIPSTICK_MAX_REGIONS ||
      (caps->band_id >= 0 && !band_id_seen(caps, (uint32_t)caps->band_id)) ||
      !label_has_id(caps->modes, caps->mode_count, caps->mode_id) ||
      !label_has_id(caps->regions, caps->region_count, caps->region_id))
    return DIPSTICK_ERR_PROTOCOL;
  return DIPSTICK_OK;
}

int dipstick_service_parse_capabilities(const char *response,
                                        dipstick_capabilities_t *capabilities)
{
  if (response == NULL || capabilities == NULL || strlen(response) >= H4_RESPONSE_MAX)
    return DIPSTICK_ERR_INVALID;
  char *copy = malloc(strlen(response) + 1);
  if (copy == NULL)
    return DIPSTICK_ERR_OVERFLOW;
  strcpy(copy, response);
  strip_command_echo(copy);
  int result = parse_caps_copy(copy, capabilities);
  free(copy);
  return result;
}

static int parse_scan_copy(char *response, dipstick_scan_result_t *scan)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "SCAN");
  if (status != DIPSTICK_OK)
    return status;
  memset(scan, 0, sizeof(*scan));
  bool have_summary = false, have_analysis = false, ended = false;
  uint16_t advertised_points = 0;
  char *line;
  while ((line = next_line(&cursor)) != NULL) {
    if (is_end(line)) { ended = true; break; }
    char *fields[9];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    if (count < 0)
      return DIPSTICK_ERR_PROTOCOL;
    if (strcmp(fields[0], "S") == 0) {
      uint32_t points, state, flags;
      int16_t slot;
      if (count != 7 || have_summary || !parse_u32(fields[1], &points) ||
          points < 2 || points > DIPSTICK_MAX_SCAN_POINTS ||
          !parse_i16(fields[2], &slot) || slot < -1 || slot >= H4_CAL_SLOTS_MAX ||
          !parse_u32(fields[3], &state) || state > 2 ||
          !parse_u32(fields[4], &flags) || flags > UINT16_MAX ||
          !parse_u32(fields[5], &scan->start_hz) ||
          !parse_u32(fields[6], &scan->stop_hz) ||
          scan->start_hz < H4_FREQUENCY_MIN || scan->stop_hz <= scan->start_hz ||
          scan->stop_hz > H4_FREQUENCY_MAX)
        return DIPSTICK_ERR_PROTOCOL;
      advertised_points = (uint16_t)points;
      scan->calibration_slot = slot;
      scan->calibration_state = (uint8_t)state;
      scan->flags = (uint16_t)flags;
      have_summary = true;
    } else if (strcmp(fields[0], "A") == 0) {
      uint32_t flags, swr;
      if (count != 8 || !have_summary || have_analysis ||
          !parse_u32(fields[1], &flags) || flags > UINT16_MAX ||
          !parse_u32(fields[2], &swr) || swr > UINT16_MAX ||
          !parse_u32(fields[3], &scan->analysis.dip_hz) ||
          !parse_u32(fields[4], &scan->analysis.bandwidth_low_hz) ||
          !parse_u32(fields[5], &scan->analysis.bandwidth_high_hz) ||
          !parse_i32(fields[6], &scan->analysis.resistance_tenths) ||
          !parse_i32(fields[7], &scan->analysis.reactance_tenths))
        return DIPSTICK_ERR_PROTOCOL;
      scan->analysis.flags = (uint16_t)flags;
      scan->analysis.swr100 = (uint16_t)swr;
      have_analysis = true;
    } else if (strcmp(fields[0], "P") == 0) {
      dipstick_sample_t sample;
      uint32_t swr;
      if (count != 8 || !have_analysis || scan->point_count == DIPSTICK_MAX_SCAN_POINTS ||
          !parse_u16(fields[1], &sample.index) || sample.index != scan->point_count ||
          !parse_u32(fields[2], &sample.frequency_hz) ||
          sample.frequency_hz < scan->start_hz || sample.frequency_hz > scan->stop_hz ||
          (scan->point_count > 0 && sample.frequency_hz <= scan->points[scan->point_count - 1].frequency_hz) ||
          !parse_u32(fields[3], &swr) || swr > UINT16_MAX ||
          !parse_i32(fields[4], &sample.gamma_re_10000) ||
          !parse_i32(fields[5], &sample.gamma_im_10000) ||
          !parse_i32(fields[6], &sample.resistance_tenths) ||
          !parse_i32(fields[7], &sample.reactance_tenths))
        return DIPSTICK_ERR_PROTOCOL;
      sample.swr100 = (uint16_t)swr;
      scan->points[scan->point_count++] = sample;
    } else {
      return DIPSTICK_ERR_PROTOCOL;
    }
  }
  if (!ended || protocol_end(&cursor) != DIPSTICK_OK || !have_summary ||
      !have_analysis || scan->point_count != advertised_points ||
      scan->analysis.flags != scan->flags)
    return DIPSTICK_ERR_PROTOCOL;
  return DIPSTICK_OK;
}

int dipstick_service_parse_scan(const char *response, dipstick_scan_result_t *scan)
{
  if (response == NULL || scan == NULL || strlen(response) >= H4_RESPONSE_MAX)
    return DIPSTICK_ERR_INVALID;
  char *copy = malloc(strlen(response) + 1);
  if (copy == NULL)
    return DIPSTICK_ERR_OVERFLOW;
  strcpy(copy, response);
  strip_command_echo(copy);
  int result = parse_scan_copy(copy, scan);
  free(copy);
  return result;
}

static int command_response(const char *command, const char *type, char **response)
{
  int result = execute_command(command, response);
  if (result != DIPSTICK_OK)
    return result;
  char *line_end = strpbrk(*response, "\r\n");
  char saved = line_end == NULL ? '\0' : *line_end;
  if (line_end != NULL) *line_end = '\0';
  char *cursor = *response;
  result = protocol_start(&cursor, type);
  if (line_end != NULL) *line_end = saved;
  if (result != DIPSTICK_OK) {
    free(*response);
    *response = NULL;
  }
  return result;
}

int dipstick_service_capabilities(dipstick_capabilities_t *capabilities)
{
  if (capabilities == NULL)
    return DIPSTICK_ERR_INVALID;
  char *response = NULL;
  int result = execute_command("dtapi caps", &response);
  if (result == DIPSTICK_OK)
    result = parse_caps_copy(response, capabilities);
  free(response);
  return result;
}

int dipstick_service_capabilities_timeout(dipstick_capabilities_t *capabilities,
                                          uint32_t timeout_ms)
{
  if (capabilities == NULL || timeout_ms == 0)
    return DIPSTICK_ERR_INVALID;
  char *response = NULL;
  int result = execute_command_timeout("dtapi caps", &response, timeout_ms);
  if (result == DIPSTICK_OK)
    result = parse_caps_copy(response, capabilities);
  free(response);
  return result;
}

static int parse_select(char *response, int band, int region, int mode)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "SELECT");
  if (status != DIPSTICK_OK)
    return status;
  char *line = next_line(&cursor);
  char *fields[6];
  int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
  int32_t actual_band, actual_region, actual_mode;
  if (count != 6 || strcmp(fields[0], "S") != 0 ||
      !parse_i32(fields[1], &actual_band) || !parse_i32(fields[2], &actual_region) ||
      !parse_i32(fields[3], &actual_mode) || actual_band != band ||
      actual_region != region || actual_mode != mode)
    return DIPSTICK_ERR_PROTOCOL;
  uint32_t target;
  int16_t slot;
  if (!parse_u32(fields[4], &target) || !parse_i16(fields[5], &slot) ||
      slot < -1 || slot >= H4_CAL_SLOTS_MAX)
    return DIPSTICK_ERR_PROTOCOL;
  return is_end(next_line(&cursor)) && protocol_end(&cursor) == DIPSTICK_OK ?
         DIPSTICK_OK : DIPSTICK_ERR_PROTOCOL;
}

int dipstick_service_scan(const dipstick_scan_request_t *request,
                          dipstick_scan_result_t *scan)
{
  if (request == NULL || scan == NULL || request->band_id < 0 ||
      request->region_id < 1 || request->region_id > 3 ||
      request->mode_id < 0 || request->points < 2 ||
      request->points > H4_SCAN_POINTS_MAX)
    return DIPSTICK_ERR_INVALID;

  dipstick_capabilities_t *caps = malloc(sizeof(*caps));
  if (caps == NULL)
    return DIPSTICK_ERR_OVERFLOW;
  int result = dipstick_service_capabilities(caps);
  if (result != DIPSTICK_OK) { free(caps); return result; }
  if (!label_has_id(caps->regions, caps->region_count, request->region_id) ||
      !label_has_id(caps->modes, caps->mode_count, request->mode_id)) {
    free(caps);
    return DIPSTICK_ERR_INVALID;
  }
  const dipstick_band_t *band = NULL;
  for (size_t i = 0; i < caps->band_count; i++)
    if (caps->bands[i].id == (uint8_t)request->band_id) { band = &caps->bands[i]; break; }
  if (band == NULL) { free(caps); return DIPSTICK_ERR_INVALID; }
  uint32_t start = band->low_hz, stop = band->high_hz;
  if (request->have_range) {
    start = request->start_hz;
    stop = request->stop_hz;
    if (start < band->low_hz || stop > band->high_hz || stop <= start) {
      free(caps);
      return DIPSTICK_ERR_INVALID;
    }
  }
  free(caps);

  char command[H4_COMMAND_MAX];
  char *response = NULL;
  snprintf(command, sizeof(command), "dtapi select %d %d %d", request->band_id,
           request->region_id, request->mode_id);
  result = command_response(command, "SELECT", &response);
  if (result != DIPSTICK_OK)
    return result;
  result = parse_select(response, request->band_id, request->region_id, request->mode_id);
  free(response);
  if (result != DIPSTICK_OK)
    return result;

  snprintf(command, sizeof(command), "dtapi scan %lu %lu %u",
           (unsigned long)start, (unsigned long)stop, request->points);
  result = execute_command(command, &response);
  if (result == DIPSTICK_OK)
    result = parse_scan_copy(response, scan);
  free(response);
  if (result == DIPSTICK_OK &&
      (scan->point_count != request->points || scan->start_hz != start || scan->stop_hz != stop))
    result = DIPSTICK_ERR_PROTOCOL;
  return result;
}

int dipstick_service_tune(uint32_t frequency_hz, dipstick_tune_result_t *result)
{
  if (result == NULL || frequency_hz < H4_FREQUENCY_MIN ||
      frequency_hz > H4_FREQUENCY_MAX)
    return DIPSTICK_ERR_INVALID;
  char command[H4_COMMAND_MAX];
  snprintf(command, sizeof(command), "dtapi tune %lu", (unsigned long)frequency_hz);
  char *response = NULL;
  int status = command_response(command, "TUNE", &response);
  if (status != DIPSTICK_OK)
    return status;
  char *cursor = response;
  status = protocol_start(&cursor, "TUNE");
  char *line = next_line(&cursor);
  char *fields[7];
  int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
  uint32_t frequency, state, swr;
  int16_t slot;
  if (status != DIPSTICK_OK || count != 7 || strcmp(fields[0], "T") != 0 ||
      !parse_u32(fields[1], &frequency) || frequency != frequency_hz ||
      !parse_i16(fields[2], &slot) || slot < -1 || slot >= H4_CAL_SLOTS_MAX ||
      !parse_u32(fields[3], &state) || state > 2 ||
      !parse_u32(fields[4], &swr) || swr > UINT16_MAX ||
      !parse_i32(fields[5], &result->resistance_tenths) ||
      !parse_i32(fields[6], &result->reactance_tenths) ||
      !is_end(next_line(&cursor)) || protocol_end(&cursor) != DIPSTICK_OK) {
    free(response);
    return DIPSTICK_ERR_PROTOCOL;
  }
  result->frequency_hz = frequency;
  result->calibration_slot = slot;
  result->calibration_state = (uint8_t)state;
  result->swr100 = (uint16_t)swr;
  free(response);
  return DIPSTICK_OK;
}

static bool valid_sweep(uint32_t start_hz, uint32_t stop_hz, uint16_t points)
{
  return start_hz >= H4_FREQUENCY_MIN && stop_hz > start_hz &&
         stop_hz <= H4_FREQUENCY_MAX && points >= 2 &&
         points <= H4_SCAN_POINTS_MAX;
}

static int parse_chart_point_fields(char **fields, int count,
                                    uint16_t expected_index,
                                    uint32_t start_hz, uint32_t stop_hz,
                                    uint32_t previous_hz,
                                    dipstick_chart_point_t *point)
{
  if (count != 4 || strcmp(fields[0], "P") != 0 ||
      !parse_u16(fields[1], &point->index) ||
      point->index != expected_index ||
      !parse_u32(fields[2], &point->frequency_hz) ||
      point->frequency_hz < start_hz || point->frequency_hz > stop_hz ||
      (expected_index > 0 && point->frequency_hz <= previous_hz) ||
      !parse_i32(fields[3], &point->value_hundredths))
    return DIPSTICK_ERR_PROTOCOL;
  return DIPSTICK_OK;
}

static int parse_chart(char *response, uint32_t start_hz, uint32_t stop_hz,
                       uint16_t points, dipstick_chart_result_t *result)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "LOSS");
  if (status != DIPSTICK_OK)
    return status;
  char *line = next_line(&cursor);
  char *fields[3];
  int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
  if (count != 2 || strcmp(fields[0], "T") != 0 ||
      strcmp(fields[1], "loss") != 0)
    return DIPSTICK_ERR_PROTOCOL;

  memset(result, 0, sizeof(*result));
  bool ended = false;
  while ((line = next_line(&cursor)) != NULL) {
    if (is_end(line)) { ended = true; break; }
    if (result->point_count >= points)
      return DIPSTICK_ERR_PROTOCOL;
    uint32_t previous_hz = result->point_count == 0 ? 0 :
      result->points[result->point_count - 1].frequency_hz;
    char *point_fields[5];
    int point_count = split_fields(line, point_fields,
                                   sizeof(point_fields) / sizeof(point_fields[0]));
    status = parse_chart_point_fields(point_fields, point_count,
                                      result->point_count, start_hz, stop_hz,
                                      previous_hz,
                                      &result->points[result->point_count]);
    if (status != DIPSTICK_OK)
      return status;
    result->point_count++;
  }
  return ended && result->point_count == points &&
         protocol_end(&cursor) == DIPSTICK_OK ? DIPSTICK_OK :
         DIPSTICK_ERR_PROTOCOL;
}

int dipstick_service_chart(const char *kind, uint32_t start_hz,
                           uint32_t stop_hz, uint16_t points,
                           dipstick_chart_result_t *result)
{
  if (kind == NULL || result == NULL || strcmp(kind, "loss") != 0 ||
      !valid_sweep(start_hz, stop_hz, points))
    return DIPSTICK_ERR_INVALID;
  char command[H4_COMMAND_MAX];
  snprintf(command, sizeof(command), "dtapi chart %s %lu %lu %u", kind,
           (unsigned long)start_hz, (unsigned long)stop_hz, points);
  char *response = NULL;
  int status = execute_long_command(command, &response);
  if (status == DIPSTICK_OK)
    status = parse_chart(response, start_hz, stop_hz, points, result);
  free(response);
  return status;
}

static int parse_filter(char *response, uint32_t start_hz, uint32_t stop_hz,
                        uint16_t points, dipstick_filter_result_t *result)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "FILTER");
  if (status != DIPSTICK_OK)
    return status;
  memset(result, 0, sizeof(*result));
  bool have_summary = false, ended = false;
  char *line;
  while ((line = next_line(&cursor)) != NULL) {
    if (is_end(line)) { ended = true; break; }
    char *fields[8];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    if (count < 0)
      return DIPSTICK_ERR_PROTOCOL;
    if (strcmp(fields[0], "F") == 0) {
      if (count != 7 || have_summary ||
          !parse_u16(fields[1], &result->filter_type) ||
          !parse_i32(fields[2], &result->peak_hundredths) ||
          !parse_u32(fields[3], &result->peak_hz) ||
          !parse_u32(fields[4], &result->notch_hz) ||
          !parse_u32(fields[5], &result->pass_low_hz) ||
          !parse_u32(fields[6], &result->pass_high_hz) ||
          result->pass_high_hz < result->pass_low_hz)
        return DIPSTICK_ERR_PROTOCOL;
      have_summary = true;
    } else if (strcmp(fields[0], "P") == 0) {
      if (!have_summary || result->point_count >= points)
        return DIPSTICK_ERR_PROTOCOL;
      uint32_t previous_hz = result->point_count == 0 ? 0 :
        result->points[result->point_count - 1].frequency_hz;
      status = parse_chart_point_fields(fields, count, result->point_count,
                                        start_hz, stop_hz, previous_hz,
                                        &result->points[result->point_count]);
      if (status != DIPSTICK_OK)
        return status;
      result->point_count++;
    } else {
      return DIPSTICK_ERR_PROTOCOL;
    }
  }
  return ended && have_summary && result->point_count == points &&
         protocol_end(&cursor) == DIPSTICK_OK ? DIPSTICK_OK :
         DIPSTICK_ERR_PROTOCOL;
}

int dipstick_service_filter(uint32_t start_hz, uint32_t stop_hz,
                            uint16_t points,
                            dipstick_filter_result_t *result)
{
  if (result == NULL || !valid_sweep(start_hz, stop_hz, points))
    return DIPSTICK_ERR_INVALID;
  char command[H4_COMMAND_MAX];
  snprintf(command, sizeof(command), "dtapi filter %lu %lu %u",
           (unsigned long)start_hz, (unsigned long)stop_hz, points);
  char *response = NULL;
  int status = execute_long_command(command, &response);
  if (status == DIPSTICK_OK)
    status = parse_filter(response, start_hz, stop_hz, points, result);
  free(response);
  return status;
}

int dipstick_service_choke(dipstick_choke_result_t *result)
{
  if (result == NULL)
    return DIPSTICK_ERR_INVALID;
  char *response = NULL;
  int status = execute_long_command("dtapi choke", &response);
  if (status != DIPSTICK_OK)
    return status;
  memset(result, 0, sizeof(*result));
  char *cursor = response;
  status = protocol_start(&cursor, "CHOKE");
  bool ended = false;
  char *line;
  while (status == DIPSTICK_OK && (line = next_line(&cursor)) != NULL) {
    if (is_end(line)) { ended = true; break; }
    char *fields[7];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    dipstick_choke_band_t *band;
    uint16_t index;
    uint32_t valid;
    int32_t blocking_hundredths, impedance_ohms;
    if (count != 6 || strcmp(fields[0], "P") != 0 ||
        result->count == DIPSTICK_MAX_CHOKE_BANDS ||
        !parse_u16(fields[1], &index) || index != result->count ||
        !copy_field(result->bands[result->count].name,
                    sizeof(result->bands[result->count].name), fields[2]) ||
        !parse_u32(fields[3], &valid) || valid > 1 ||
        !parse_i32(fields[4], &blocking_hundredths) ||
        !parse_i32(fields[5], &impedance_ohms)) {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
    band = &result->bands[result->count++];
    band->valid = valid != 0;
    if ((!band->valid && (blocking_hundredths != 0 || impedance_ohms != 0)) ||
        (band->valid && impedance_ohms < 0)) {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
    band->blocking_hundredths = blocking_hundredths;
    band->impedance_ohms = impedance_ohms;
  }
  if (status == DIPSTICK_OK &&
      (!ended || result->count == 0 || protocol_end(&cursor) != DIPSTICK_OK))
    status = DIPSTICK_ERR_PROTOCOL;
  free(response);
  return status;
}

bool dipstick_service_sd_filename_valid(const char *name)
{
  if (name == NULL || *name == '\0' || strcmp(name, ".") == 0 ||
      strcmp(name, "..") == 0 ||
      strlen(name) > DIPSTICK_SD_FILENAME_MAX_LEN)
    return false;
  for (const unsigned char *p = (const unsigned char *)name; *p; p++)
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
          (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.'))
      return false;
  return true;
}

static int execute_sd_command(const char *command, char **response_out)
{
  uint32_t timeout_ms = service_timeout_ms;
  if (timeout_ms < H4_SD_COMMAND_TIMEOUT_MS)
    timeout_ms = H4_SD_COMMAND_TIMEOUT_MS;
  return execute_command_timeout(command, response_out, timeout_ms);
}

int dipstick_service_sd_list(dipstick_sd_list_t *result)
{
  if (result == NULL)
    return DIPSTICK_ERR_INVALID;
  memset(result, 0, sizeof(*result));
  char *response = NULL;
  int status = execute_sd_command("dtapi sd list", &response);
  if (status != DIPSTICK_OK)
    return status;

  char *cursor = response;
  status = protocol_start(&cursor, "SDFILES");
  bool ended = false;
  char *line;
  while (status == DIPSTICK_OK && (line = next_line(&cursor)) != NULL) {
    if (is_end(line)) {
      ended = true;
      break;
    }
    char *fields[4];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    uint32_t size;
    if (count != 3 || strcmp(fields[0], "F") != 0 ||
        !dipstick_service_sd_filename_valid(fields[1]) ||
        !parse_u32(fields[2], &size) ||
        result->count >= DIPSTICK_SD_MAX_FILES) {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
    for (size_t i = 0; i < result->count; i++) {
      if (strcmp(result->files[i].name, fields[1]) == 0) {
        status = DIPSTICK_ERR_PROTOCOL;
        break;
      }
    }
    if (status != DIPSTICK_OK)
      break;
    dipstick_sd_entry_t *entry = &result->files[result->count++];
    if (!copy_field(entry->name, sizeof(entry->name), fields[1])) {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
    entry->size = size;
  }
  if (status == DIPSTICK_OK &&
      (!ended || protocol_end(&cursor) != DIPSTICK_OK))
    status = DIPSTICK_ERR_PROTOCOL;
  free(response);
  if (status != DIPSTICK_OK)
    memset(result, 0, sizeof(*result));
  return status;
}

static bool sd_filesystem_valid(const char *filesystem)
{
  size_t length = strlen(filesystem);
  if (length == 0 || length > 16)
    return false;
  for (const unsigned char *p = (const unsigned char *)filesystem; *p; p++)
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
          (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.'))
      return false;
  return true;
}

int dipstick_service_sd_info(dipstick_sd_info_t *result)
{
  if (result == NULL)
    return DIPSTICK_ERR_INVALID;
  memset(result, 0, sizeof(*result));
  char *response = NULL;
  int status = execute_sd_command("dtapi sd info", &response);
  if (status != DIPSTICK_OK)
    return status;

  char *cursor = response;
  status = protocol_start(&cursor, "SDINFO");
  bool have_info = false, ended = false;
  char *line;
  while (status == DIPSTICK_OK && (line = next_line(&cursor)) != NULL) {
    if (is_end(line)) {
      ended = true;
      break;
    }
    char *fields[4];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    uint32_t present;
    if (count != 3 || have_info || strcmp(fields[0], "P") != 0 ||
        !parse_u32(fields[1], &present) || present > 1 ||
        !sd_filesystem_valid(fields[2]) ||
        (present == 0 && strcmp(fields[2], "none") != 0) ||
        (present == 1 && strcmp(fields[2], "none") == 0)) {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
    result->present = present != 0;
    if (!copy_field(result->filesystem, sizeof(result->filesystem), fields[2])) {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
    have_info = true;
  }
  if (status == DIPSTICK_OK &&
      (!ended || !have_info || protocol_end(&cursor) != DIPSTICK_OK))
    status = DIPSTICK_ERR_PROTOCOL;
  free(response);
  if (status != DIPSTICK_OK)
    memset(result, 0, sizeof(*result));
  return status;
}

typedef struct {
  uint8_t quartet[4];
  size_t quartet_length;
  size_t written;
  size_t expected;
  uint8_t *output;
  size_t capacity;
  bool finished;
} sd_base64_decoder_t;

static void secure_clear(void *buffer, size_t length)
{
  volatile uint8_t *bytes = buffer;
  while (length-- > 0)
    *bytes++ = 0;
}

static int base64_digit(char ch)
{
  if (ch >= 'A' && ch <= 'Z') return ch - 'A';
  if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
  if (ch >= '0' && ch <= '9') return ch - '0' + 52;
  if (ch == '+') return 62;
  if (ch == '/') return 63;
  if (ch == '=') return 64;
  return -1;
}

static bool decode_sd_base64(const char *text, sd_base64_decoder_t *decoder)
{
  if (text == NULL || *text == '\0' || decoder == NULL)
    return false;
  for (const char *p = text; *p; p++) {
    int digit = base64_digit(*p);
    if (digit < 0 || decoder->finished ||
        (digit == 64 && decoder->quartet_length < 2))
      return false;
    decoder->quartet[decoder->quartet_length++] = (uint8_t)digit;
    if (decoder->quartet_length != 4)
      continue;
    uint8_t *q = decoder->quartet;
    if (q[0] == 64 || q[1] == 64 || (q[2] == 64 && q[3] != 64))
      return false;
    size_t produced = q[2] == 64 ? 1 : q[3] == 64 ? 2 : 3;
    if (decoder->written > decoder->capacity ||
        produced > decoder->capacity - decoder->written ||
        decoder->written > decoder->expected ||
        produced > decoder->expected - decoder->written)
      return false;
    decoder->output[decoder->written++] = (uint8_t)((q[0] << 2) | (q[1] >> 4));
    if (produced > 1)
      decoder->output[decoder->written++] =
        (uint8_t)((q[1] << 4) | (q[2] >> 2));
    if (produced > 2)
      decoder->output[decoder->written++] =
        (uint8_t)((q[2] << 6) | q[3]);
    if (produced < 3)
      decoder->finished = true;
    decoder->quartet_length = 0;
  }
  return true;
}

int dipstick_service_sd_read(const char *name, uint8_t *data,
                             size_t capacity, size_t *length)
{
  if (!dipstick_service_sd_filename_valid(name) || data == NULL ||
      length == NULL)
    return DIPSTICK_ERR_INVALID;
  *length = 0;
  char command[H4_COMMAND_MAX];
  int command_length = snprintf(command, sizeof(command),
                                "dtapi sd read %s", name);
  if (command_length < 0 || (size_t)command_length >= sizeof(command))
    return DIPSTICK_ERR_INVALID;
  char *response = NULL;
  int status = execute_sd_command(command, &response);
  if (status != DIPSTICK_OK)
    return status;

  char returned_name[DIPSTICK_SD_FILENAME_MAX_LEN + 1] = {0};
  char *cursor = response;
  status = protocol_start(&cursor, "SDFILE");
  bool have_name = false, have_size = false, ended = false;
  uint32_t expected_size = 0;
  sd_base64_decoder_t decoder = {
    .output = data,
    .capacity = capacity,
  };
  char *line;
  while (status == DIPSTICK_OK && (line = next_line(&cursor)) != NULL) {
    if (is_end(line)) {
      ended = true;
      break;
    }
    char *fields[3];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    if (count == 2 && strcmp(fields[0], "N") == 0 && !have_name &&
        dipstick_service_sd_filename_valid(fields[1]) &&
        copy_field(returned_name, sizeof(returned_name), fields[1]) &&
        strcmp(returned_name, name) == 0) {
      have_name = true;
    } else if (count == 2 && strcmp(fields[0], "S") == 0 && have_name &&
               !have_size && parse_u32(fields[1], &expected_size)) {
      if (expected_size > DIPSTICK_SD_FILE_MAX_BYTES ||
          expected_size > capacity) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      decoder.expected = expected_size;
      have_size = true;
    } else if (count == 2 && strcmp(fields[0], "D") == 0 && have_size &&
               decode_sd_base64(fields[1], &decoder)) {
    } else {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
  }
  if (status == DIPSTICK_OK &&
      (!ended || !have_name || !have_size || decoder.quartet_length != 0 ||
       decoder.written != expected_size || protocol_end(&cursor) != DIPSTICK_OK))
    status = DIPSTICK_ERR_PROTOCOL;
  if (status == DIPSTICK_OK)
    *length = decoder.written;
  else
    secure_clear(data, decoder.written);
  secure_clear(response, H4_RESPONSE_MAX);
  free(response);
  return status;
}

static int parse_calibration(char *response, dipstick_calibration_t *calibration)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "CAL");
  if (status != DIPSTICK_OK)
    return status;
  char *line = next_line(&cursor);
  char *fields[9];
  int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
  uint32_t flags, range, step, warning, complete, active;
  if (count != 9 || strcmp(fields[0], "S") != 0 ||
      !parse_u32(fields[1], &flags) || flags > UINT16_MAX ||
      !parse_u32(fields[2], &range) || range >= CAL_RANGE_COUNT ||
      !parse_u32(fields[3], &step) || step > UINT8_MAX ||
      !parse_u32(fields[4], &warning) || warning > UINT8_MAX ||
      !parse_u32(fields[5], &complete) || complete > 1 ||
      !parse_u32(fields[6], &active) || active > 1 ||
      !parse_u32(fields[7], &calibration->start_hz) ||
      !parse_u32(fields[8], &calibration->stop_hz) ||
      !is_end(next_line(&cursor)) || protocol_end(&cursor) != DIPSTICK_OK)
    return DIPSTICK_ERR_PROTOCOL;
  calibration->flags = (uint16_t)flags;
  calibration->range = (uint8_t)range;
  calibration->step = (uint8_t)step;
  calibration->warning = (uint8_t)warning;
  calibration->complete = (uint8_t)complete;
  calibration->active = (uint8_t)active;
  return DIPSTICK_OK;
}

int dipstick_service_calibration(const char *action, int range,
                                 dipstick_calibration_t *calibration)
{
  if (action == NULL || calibration == NULL)
    return DIPSTICK_ERR_INVALID;
  char command[H4_COMMAND_MAX];
  if (strcmp(action, "status") == 0 || strcmp(action, "abort") == 0 ||
      strcmp(action, "open") == 0 || strcmp(action, "short") == 0 ||
      strcmp(action, "load") == 0) {
    snprintf(command, sizeof(command), "dtapi cal %s", action);
  } else if (strcmp(action, "begin") == 0 && range >= 0 && range < CAL_RANGE_COUNT) {
    snprintf(command, sizeof(command), "dtapi cal begin %d", range);
  } else {
    return DIPSTICK_ERR_INVALID;
  }
  char *response = NULL;
  int result = execute_command(command, &response);
  if (result == DIPSTICK_OK)
    result = parse_calibration(response, calibration);
  free(response);
  return result;
}

int dipstick_service_cable(dipstick_cable_result_t *result)
{
  if (result == NULL)
    return DIPSTICK_ERR_INVALID;
  char *response = NULL;
  int status = command_response("dtapi cable", "CABLE", &response);
  if (status != DIPSTICK_OK)
    return status;
  memset(result, 0, sizeof(*result));
  char *cursor = response;
  status = protocol_start(&cursor, "CABLE");
  bool have_header = false, ended = false;
  char *line;
  while (status == DIPSTICK_OK && (line = next_line(&cursor)) != NULL) {
    if (is_end(line)) { ended = true; break; }
    char *fields[7];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    if (count < 0) { status = DIPSTICK_ERR_PROTOCOL; break; }
    if (strcmp(fields[0], "C") == 0) {
      uint32_t flags;
      if (count != 7 || have_header || !parse_u32(fields[1], &flags) || flags > UINT16_MAX ||
          !parse_i32(fields[2], &result->delay_ps) ||
          !parse_u32(fields[3], &result->low_hz) || !parse_u32(fields[4], &result->high_hz) ||
          !parse_i32(fields[5], &result->loss_low_hundredths) ||
          !parse_i32(fields[6], &result->loss_high_hundredths)) {
        status = DIPSTICK_ERR_PROTOCOL;
        break;
      }
      result->flags = (uint16_t)flags;
      have_header = true;
    } else if (strcmp(fields[0], "L") == 0) {
      dipstick_loss_point_t *point;
      if (count != 3 || result->point_count == 12) { status = DIPSTICK_ERR_PROTOCOL; break; }
      point = &result->points[result->point_count];
      if (!parse_u32(fields[1], &point->frequency_hz) ||
          !parse_i32(fields[2], &point->loss_hundredths)) {
        status = DIPSTICK_ERR_PROTOCOL;
        break;
      }
      result->point_count++;
    } else {
      status = DIPSTICK_ERR_PROTOCOL;
      break;
    }
  }
  if (status == DIPSTICK_OK && (!ended || protocol_end(&cursor) != DIPSTICK_OK ||
                                !have_header || result->point_count != 12))
    status = DIPSTICK_ERR_PROTOCOL;
  free(response);
  return status;
}

int dipstick_service_coax(const char *action, dipstick_coax_result_t *result)
{
  if (action == NULL || result == NULL ||
      (strcmp(action, "open") != 0 && strcmp(action, "short") != 0))
    return DIPSTICK_ERR_INVALID;
  char command[H4_COMMAND_MAX];
  snprintf(command, sizeof(command), "dtapi coax %s", action);
  char *response = NULL;
  int status = command_response(command, "COAX", &response);
  if (status != DIPSTICK_OK)
    return status;
  memset(result, 0, sizeof(*result));
  char *cursor = response;
  status = protocol_start(&cursor, "COAX");
  char *line = next_line(&cursor);
  char *fields[8];
  int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
  uint32_t flags;
  if (status != DIPSTICK_OK || count < 0 || strcmp(fields[0], "X") != 0) {
    free(response);
    return status == DIPSTICK_OK ? DIPSTICK_ERR_PROTOCOL : status;
  }
  if (strcmp(action, "open") == 0) {
    if (count != 8 || !parse_i16(fields[1], &result->status) ||
        !parse_u32(fields[2], &flags) || flags > UINT16_MAX ||
        !parse_i32(fields[3], &result->delay_ps) ||
        !parse_u32(fields[4], &result->low_hz) || !parse_u32(fields[5], &result->high_hz) ||
        !parse_i32(fields[6], &result->loss_low_hundredths) ||
        !parse_i32(fields[7], &result->loss_high_hundredths))
      status = DIPSTICK_ERR_PROTOCOL;
  } else {
    if (count != 6 || !parse_i32(fields[1], &result->z0_hundredths) ||
        !parse_u32(fields[2], &flags) || flags > UINT16_MAX ||
        !parse_i32(fields[3], &result->delay_ps) ||
        !parse_u32(fields[4], &result->low_hz) || !parse_u32(fields[5], &result->high_hz))
      status = DIPSTICK_ERR_PROTOCOL;
  }
  if (status == DIPSTICK_OK) {
    result->flags = (uint16_t)flags;
    if (!is_end(next_line(&cursor)) || protocol_end(&cursor) != DIPSTICK_OK)
      status = DIPSTICK_ERR_PROTOCOL;
  }
  free(response);
  if (status == DIPSTICK_OK &&
      ((strcmp(action, "open") == 0 && result->status < 0) ||
       (strcmp(action, "short") == 0 && result->z0_hundredths == INT32_MIN + 1)))
    status = DIPSTICK_ERR_INVALID;
  return status;
}

static int parse_saved_record(char *line, dipstick_saved_result_t *saved)
{
  char *fields[9];
  int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
  uint32_t band, swr, curve;
  if (count != 9 || strcmp(fields[0], "S") != 0 ||
      !parse_i16(fields[1], &saved->index) || saved->index < 0 ||
      !parse_u16(fields[2], &saved->sequence) || saved->sequence == 0 ||
      !parse_u32(fields[3], &band) || band >= DIPSTICK_MAX_BANDS ||
      !parse_u32(fields[4], &swr) || swr > UINT16_MAX ||
      !parse_u32(fields[5], &saved->dip_hz) ||
      !parse_u32(fields[6], &saved->start_hz) ||
      !parse_u32(fields[7], &saved->stop_hz) || saved->stop_hz <= saved->start_hz ||
      !parse_u32(fields[8], &curve) || curve > DIPSTICK_MAX_RESULT_CURVE)
    return DIPSTICK_ERR_PROTOCOL;
  saved->band_id = (uint8_t)band;
  saved->swr100 = (uint16_t)swr;
  saved->curve_count = (uint16_t)curve;
  return DIPSTICK_OK;
}

static int parse_saved_response(char *response, dipstick_saved_result_t *saved,
                                bool require_curve)
{
  char *cursor = response;
  int status = protocol_start(&cursor, "RESULTS");
  if (status != DIPSTICK_OK)
    return status;
  char *line = next_line(&cursor);
  status = parse_saved_record(line, saved);
  if (status != DIPSTICK_OK)
    return status;
  uint16_t curve_count = 0;
  while ((line = next_line(&cursor)) != NULL && !is_end(line)) {
    char *fields[3];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    uint16_t index, swr;
    if (!require_curve || count != 3 || strcmp(fields[0], "C") != 0 ||
        !parse_u16(fields[1], &index) || index != curve_count ||
        !parse_u16(fields[2], &swr) || curve_count >= saved->curve_count)
      return DIPSTICK_ERR_PROTOCOL;
    saved->curve[curve_count++] = swr;
  }
  if (line == NULL || (require_curve && curve_count != saved->curve_count) ||
      protocol_end(&cursor) != DIPSTICK_OK)
    return DIPSTICK_ERR_PROTOCOL;
  saved->curve_loaded = require_curve;
  return DIPSTICK_OK;
}

static int fetch_saved(uint16_t sequence, dipstick_saved_result_t *saved)
{
  if (sequence == 0 || saved == NULL)
    return DIPSTICK_ERR_INVALID;
  char command[H4_COMMAND_MAX];
  snprintf(command, sizeof(command), "dtapi results get %u", sequence);
  char *response = NULL;
  int result = execute_command(command, &response);
  if (result == DIPSTICK_OK)
    result = parse_saved_response(response, saved, true);
  if (result == DIPSTICK_OK && saved->sequence != sequence)
    result = DIPSTICK_ERR_PROTOCOL;
  free(response);
  return result;
}

int dipstick_service_results(const char *action, uint16_t sequence,
                             uint16_t other_sequence, dipstick_results_t *results)
{
  if (action == NULL || results == NULL)
    return DIPSTICK_ERR_INVALID;
  memset(results, 0, sizeof(*results));
  results->affected_index = -1;
  char command[H4_COMMAND_MAX];
  if (strcmp(action, "list") == 0) {
    char *response = NULL;
    int status = command_response("dtapi results list", "RESULTS", &response);
    if (status != DIPSTICK_OK)
      return status;
    char *cursor = response;
    status = protocol_start(&cursor, "RESULTS");
    bool ended = false;
    char *line;
    while (status == DIPSTICK_OK && (line = next_line(&cursor)) != NULL) {
      if (is_end(line)) { ended = true; break; }
      if (results->count == DIPSTICK_MAX_SAVED) { status = DIPSTICK_ERR_PROTOCOL; break; }
      status = parse_saved_record(line, &results->items[results->count]);
      if (status == DIPSTICK_OK)
        results->count++;
    }
    if (status == DIPSTICK_OK && (!ended || protocol_end(&cursor) != DIPSTICK_OK))
      status = DIPSTICK_ERR_PROTOCOL;
    free(response);
    return status;
  }
  if (strcmp(action, "save") == 0) {
    char *response = NULL;
    int status = command_response("dtapi results save", "RESULTS", &response);
    if (status != DIPSTICK_OK)
      return status;
    char *cursor = response;
    status = protocol_start(&cursor, "RESULTS");
    char *line = next_line(&cursor);
    char *fields[3];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    if (status == DIPSTICK_OK && (count != 3 || strcmp(fields[0], "SAVED") != 0 ||
        !parse_i16(fields[1], &results->affected_index) || results->affected_index < 0 ||
        !parse_u16(fields[2], &results->affected_sequence) || results->affected_sequence == 0 ||
        !is_end(next_line(&cursor)) || protocol_end(&cursor) != DIPSTICK_OK))
      status = DIPSTICK_ERR_PROTOCOL;
    free(response);
    return status;
  }
  if (strcmp(action, "delete") == 0) {
    if (sequence == 0)
      return DIPSTICK_ERR_INVALID;
    snprintf(command, sizeof(command), "dtapi results delete %u", sequence);
    char *response = NULL;
    int status = command_response(command, "RESULTS", &response);
    if (status != DIPSTICK_OK)
      return status;
    char *cursor = response;
    status = protocol_start(&cursor, "RESULTS");
    char *line = next_line(&cursor);
    char *fields[2];
    int count = split_fields(line, fields, sizeof(fields) / sizeof(fields[0]));
    uint16_t deleted;
    if (status == DIPSTICK_OK && (count != 2 || strcmp(fields[0], "DELETED") != 0 ||
        !parse_u16(fields[1], &deleted) || deleted != sequence ||
        !is_end(next_line(&cursor)) || protocol_end(&cursor) != DIPSTICK_OK))
      status = DIPSTICK_ERR_PROTOCOL;
    if (status == DIPSTICK_OK) results->affected_sequence = deleted;
    free(response);
    return status;
  }
  if (strcmp(action, "get") == 0) {
    int status = fetch_saved(sequence, &results->items[0]);
    if (status == DIPSTICK_OK) results->count = 1;
    return status;
  }
  if (strcmp(action, "compare") == 0) {
    if (sequence == 0 || other_sequence == 0 || sequence == other_sequence)
      return DIPSTICK_ERR_INVALID;
    int status = fetch_saved(sequence, &results->items[0]);
    if (status != DIPSTICK_OK) return status;
    status = fetch_saved(other_sequence, &results->items[1]);
    if (status == DIPSTICK_OK) results->count = 2;
    return status;
  }
  return DIPSTICK_ERR_INVALID;
}

int dipstick_service_command(const char *command, char *response,
                             size_t response_size)
{
  if (command == NULL || response == NULL || response_size == 0 ||
      !dipstick_command_is_allowed(command))
    return DIPSTICK_ERR_INVALID;
  response[0] = '\0';
  char *output = NULL;
  uint32_t timeout_ms = dipstick_command_timeout_ms(command,
                                                     service_timeout_ms);
  int result = execute_command_timeout(command, &output, timeout_ms);
  if (result == DIPSTICK_OK) {
    size_t output_length = strlen(output);
    if (output_length >= response_size)
      result = DIPSTICK_ERR_OVERFLOW;
    else
      memcpy(response, output, output_length + 1U);
  }
  free(output);
  if (result != DIPSTICK_OK)
    response[0] = '\0';
  return result;
}