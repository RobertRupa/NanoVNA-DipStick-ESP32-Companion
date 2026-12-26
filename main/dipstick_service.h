#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DIPSTICK_MAX_BANDS 32
#define DIPSTICK_MAX_MODES 8
#define DIPSTICK_MAX_REGIONS 3
#define DIPSTICK_MAX_ADVANCED 16
#define DIPSTICK_NAME_MAX_LEN 48
#define DIPSTICK_MAX_SCAN_POINTS 201
#define DIPSTICK_MAX_SAVED 16
#define DIPSTICK_MAX_RESULT_CURVE 201
#define DIPSTICK_MAX_CHOKE_BANDS 32
#define DIPSTICK_SD_MAX_FILES 32
#define DIPSTICK_SD_FILENAME_MAX_LEN 48
#define DIPSTICK_SD_FILE_MAX_BYTES 4096

enum {
  DIPSTICK_FEATURE_SCAN = 1U << 0,
  DIPSTICK_FEATURE_TUNE = 1U << 1,
  DIPSTICK_FEATURE_CALIBRATION = 1U << 2,
  DIPSTICK_FEATURE_CABLE = 1U << 3,
  DIPSTICK_FEATURE_COAX = 1U << 4,
  DIPSTICK_FEATURE_RESULTS = 1U << 5,
  DIPSTICK_FEATURE_CONFIG = 1U << 6,
  DIPSTICK_FEATURE_CHART = 1U << 7,
  DIPSTICK_FEATURE_ADVANCED = 1U << 8,
  DIPSTICK_FEATURE_LOSS = 1U << 9,
  DIPSTICK_FEATURE_FILTER = 1U << 10,
  DIPSTICK_FEATURE_CHOKE = 1U << 11,
  DIPSTICK_FEATURE_SD_FILES = 1U << 12,
  DIPSTICK_FEATURE_SD_INFO = 1U << 13,
  DIPSTICK_FEATURE_LEGACY = (1U << 6) - 1,
  DIPSTICK_FEATURE_ALL = (1U << 14) - 1,
};

enum {
  DIPSTICK_OK = 0,
  DIPSTICK_ERR_INVALID = -1,
  DIPSTICK_ERR_TIMEOUT = -2,
  DIPSTICK_ERR_TRANSPORT = -3,
  DIPSTICK_ERR_PROTOCOL = -4,
  DIPSTICK_ERR_NOT_FOUND = -5,
  DIPSTICK_ERR_OVERFLOW = -6,
  DIPSTICK_ERR_NO_RESULT = -7,
};

typedef int (*dipstick_transport_fn)(void *context, const char *command,
                                     char *response, size_t response_size,
                                     uint32_t timeout_ms);

typedef struct {
  uint8_t id;
  uint32_t low_hz, high_hz;
  int8_t calibration_slot;
  char name[48];
} dipstick_band_t;

typedef struct {
  uint8_t id;
  char name[32];
} dipstick_label_t;

typedef struct {
  char id[16];
  char name[48];
} dipstick_advanced_t;

typedef struct {
  int8_t band_id, region_id, mode_id;
  uint32_t target_hz;
  uint8_t calibration_state;
  uint16_t calibration_flags;
  uint32_t calibration_start_hz, calibration_stop_hz;
  uint32_t features;
  char name[DIPSTICK_NAME_MAX_LEN];
  size_t band_count, mode_count, region_count;
  dipstick_band_t bands[DIPSTICK_MAX_BANDS];
  dipstick_label_t modes[DIPSTICK_MAX_MODES];
  dipstick_label_t regions[DIPSTICK_MAX_REGIONS];
  size_t advanced_count;
  dipstick_advanced_t advanced[DIPSTICK_MAX_ADVANCED];
} dipstick_capabilities_t;

typedef struct {
  uint16_t flags, swr100;
  uint32_t dip_hz, bandwidth_low_hz, bandwidth_high_hz;
  int32_t resistance_tenths, reactance_tenths;
} dipstick_analysis_t;

typedef struct {
  uint16_t index, swr100;
  uint32_t frequency_hz;
  int32_t gamma_re_10000, gamma_im_10000;
  int32_t resistance_tenths, reactance_tenths;
} dipstick_sample_t;

typedef struct {
  uint16_t point_count;
  int16_t calibration_slot;
  uint8_t calibration_state;
  uint16_t flags;
  uint32_t start_hz, stop_hz;
  dipstick_analysis_t analysis;
  dipstick_sample_t points[DIPSTICK_MAX_SCAN_POINTS];
} dipstick_scan_result_t;

typedef struct {
  uint32_t frequency_hz;
  int16_t calibration_slot;
  uint8_t calibration_state;
  uint16_t swr100;
  int32_t resistance_tenths, reactance_tenths;
} dipstick_tune_result_t;

typedef struct {
  int8_t band_id, region_id, mode_id;
  bool have_range;
  uint32_t start_hz, stop_hz;
  uint16_t points;
} dipstick_scan_request_t;

typedef struct {
  uint16_t flags;
  uint8_t range, step, warning, complete, active;
  uint32_t start_hz, stop_hz;
} dipstick_calibration_t;

typedef struct {
  uint32_t frequency_hz;
  int32_t loss_hundredths;
} dipstick_loss_point_t;

typedef struct {
  uint16_t index;
  uint32_t frequency_hz;
  int32_t value_hundredths;
} dipstick_chart_point_t;

typedef struct {
  uint16_t point_count;
  dipstick_chart_point_t points[DIPSTICK_MAX_SCAN_POINTS];
} dipstick_chart_result_t;

typedef struct {
  uint16_t filter_type;
  int32_t peak_hundredths;
  uint32_t peak_hz, notch_hz, pass_low_hz, pass_high_hz;
  uint16_t point_count;
  dipstick_chart_point_t points[DIPSTICK_MAX_SCAN_POINTS];
} dipstick_filter_result_t;

typedef struct {
  char name[DIPSTICK_NAME_MAX_LEN];
  bool valid;
  int32_t blocking_hundredths, impedance_ohms;
} dipstick_choke_band_t;

typedef struct {
  size_t count;
  dipstick_choke_band_t bands[DIPSTICK_MAX_CHOKE_BANDS];
} dipstick_choke_result_t;

typedef struct {
  char name[DIPSTICK_SD_FILENAME_MAX_LEN + 1];
  uint32_t size;
} dipstick_sd_entry_t;

typedef struct {
  size_t count;
  dipstick_sd_entry_t files[DIPSTICK_SD_MAX_FILES];
} dipstick_sd_list_t;

typedef struct {
  bool present;
  char filesystem[17];
} dipstick_sd_info_t;

typedef struct {
  uint16_t flags;
  int32_t delay_ps, loss_low_hundredths, loss_high_hundredths;
  uint32_t low_hz, high_hz;
  size_t point_count;
  dipstick_loss_point_t points[12];
} dipstick_cable_result_t;

typedef struct {
  int16_t status;
  uint16_t flags;
  int32_t z0_hundredths, delay_ps;
  int32_t loss_low_hundredths, loss_high_hundredths;
  uint32_t low_hz, high_hz;
} dipstick_coax_result_t;

typedef struct {
  int16_t index;
  uint16_t sequence, swr100;
  uint8_t band_id;
  uint32_t dip_hz, start_hz, stop_hz;
  uint16_t curve_count;
  bool curve_loaded;
  uint16_t curve[DIPSTICK_MAX_RESULT_CURVE];
} dipstick_saved_result_t;

typedef struct {
  int16_t affected_index;
  uint16_t affected_sequence;
  size_t count;
  dipstick_saved_result_t items[DIPSTICK_MAX_SAVED];
} dipstick_results_t;

void dipstick_service_init(dipstick_transport_fn transport, void *context,
                           uint32_t timeout_ms);
int dipstick_service_parse_capabilities(const char *response,
                                        dipstick_capabilities_t *capabilities);
int dipstick_service_parse_scan(const char *response,
                                dipstick_scan_result_t *scan);
int dipstick_service_capabilities(dipstick_capabilities_t *capabilities);
int dipstick_service_capabilities_timeout(dipstick_capabilities_t *capabilities,
                                          uint32_t timeout_ms);
int dipstick_service_scan(const dipstick_scan_request_t *request,
                          dipstick_scan_result_t *scan);
int dipstick_service_tune(uint32_t frequency_hz, dipstick_tune_result_t *result);
int dipstick_service_chart(const char *kind, uint32_t start_hz,
                           uint32_t stop_hz, uint16_t points,
                           dipstick_chart_result_t *result);
int dipstick_service_filter(uint32_t start_hz, uint32_t stop_hz,
                            uint16_t points,
                            dipstick_filter_result_t *result);
int dipstick_service_choke(dipstick_choke_result_t *result);
int dipstick_service_sd_list(dipstick_sd_list_t *result);
int dipstick_service_sd_info(dipstick_sd_info_t *result);
int dipstick_service_sd_read(const char *name, uint8_t *data,
                             size_t capacity, size_t *length);
bool dipstick_service_sd_filename_valid(const char *name);
int dipstick_service_calibration(const char *action, int range,
                                 dipstick_calibration_t *calibration);
int dipstick_service_cable(dipstick_cable_result_t *result);
int dipstick_service_coax(const char *action, dipstick_coax_result_t *result);
int dipstick_service_results(const char *action, uint16_t sequence,
                             uint16_t other_sequence, dipstick_results_t *results);
int dipstick_service_command(const char *command, char *response,
                             size_t response_size);