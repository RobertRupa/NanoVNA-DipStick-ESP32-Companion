#include "battery_monitor.h"

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32C5

#include "driver/gpio.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define BATTERY_SENSE_GPIO GPIO_NUM_26
#define BATTERY_ADC_CHANNEL ADC_CHANNEL_5
#define BATTERY_SAMPLE_COUNT 16
#define BATTERY_PRESENT_THRESHOLD_MV 1000
#define BATTERY_DIVIDER_MULTIPLIER 2

static adc_oneshot_unit_handle_t adc_unit;
static adc_cali_handle_t adc_calibration;
static SemaphoreHandle_t battery_mutex;

esp_err_t battery_monitor_init(void)
{
  if (adc_unit != NULL && battery_mutex != NULL)
    return ESP_OK;

  gpio_config_t sense_gpio_config = {
    .pin_bit_mask = 1ULL << BATTERY_SENSE_GPIO,
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  esp_err_t err = gpio_config(&sense_gpio_config);
  if (err != ESP_OK)
    return err;
  err = gpio_set_level(BATTERY_SENSE_GPIO, 0);
  if (err != ESP_OK)
    return err;

  const adc_oneshot_unit_init_cfg_t unit_config = {
    .unit_id = ADC_UNIT_1,
  };
  err = adc_oneshot_new_unit(&unit_config, &adc_unit);
  if (err != ESP_OK)
    return err;

  const adc_oneshot_chan_cfg_t channel_config = {
    .atten = ADC_ATTEN_DB_12,
    .bitwidth = ADC_BITWIDTH_DEFAULT,
  };
  err = adc_oneshot_config_channel(adc_unit, BATTERY_ADC_CHANNEL,
                                   &channel_config);
  if (err != ESP_OK)
    goto cleanup_adc;

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
  const adc_cali_curve_fitting_config_t calibration_config = {
    .unit_id = ADC_UNIT_1,
    .chan = BATTERY_ADC_CHANNEL,
    .atten = ADC_ATTEN_DB_12,
    .bitwidth = ADC_BITWIDTH_DEFAULT,
  };
  err = adc_cali_create_scheme_curve_fitting(&calibration_config,
                                              &adc_calibration);
  if (err != ESP_OK)
    goto cleanup_adc;
#else
  err = ESP_ERR_NOT_SUPPORTED;
  goto cleanup_adc;
#endif

  battery_mutex = xSemaphoreCreateMutex();
  if (battery_mutex == NULL) {
    err = ESP_ERR_NO_MEM;
    goto cleanup_calibration;
  }
  return ESP_OK;

cleanup_calibration:
  adc_cali_delete_scheme_curve_fitting(adc_calibration);
  adc_calibration = NULL;
cleanup_adc:
  adc_oneshot_del_unit(adc_unit);
  adc_unit = NULL;
  return err;
}

esp_err_t battery_monitor_read(battery_status_t *status)
{
  if (status == NULL)
    return ESP_ERR_INVALID_ARG;
  if (adc_unit == NULL || adc_calibration == NULL || battery_mutex == NULL)
    return ESP_ERR_INVALID_STATE;
  if (xSemaphoreTake(battery_mutex, portMAX_DELAY) != pdTRUE)
    return ESP_ERR_TIMEOUT;

  esp_err_t err = gpio_set_level(BATTERY_SENSE_GPIO, 1);
  if (err == ESP_OK) {
    TickType_t settle_ticks = pdMS_TO_TICKS(5);
    if (settle_ticks == 0)
      settle_ticks = 1;
    vTaskDelay(settle_ticks);
    uint64_t pin_voltage_sum_mv = 0;
    for (unsigned int sample = 0; sample < BATTERY_SAMPLE_COUNT; sample++) {
      int pin_voltage_mv = 0;
      err = adc_oneshot_get_calibrated_result(adc_unit, adc_calibration,
                                               BATTERY_ADC_CHANNEL,
                                               &pin_voltage_mv);
      if (err != ESP_OK)
        break;
      pin_voltage_sum_mv += (uint32_t)pin_voltage_mv;
    }
    esp_err_t disable_err = gpio_set_level(BATTERY_SENSE_GPIO, 0);
    if (err == ESP_OK && disable_err != ESP_OK)
      err = disable_err;
    if (err == ESP_OK) {
      status->voltage_mv = (uint32_t)((pin_voltage_sum_mv *
                            BATTERY_DIVIDER_MULTIPLIER +
                            BATTERY_SAMPLE_COUNT / 2) /
                           BATTERY_SAMPLE_COUNT);
      status->battery_present =
          status->voltage_mv >= BATTERY_PRESENT_THRESHOLD_MV;
    }
  }

  xSemaphoreGive(battery_mutex);
  return err;
}

#else

esp_err_t battery_monitor_init(void)
{
  return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t battery_monitor_read(battery_status_t *status)
{
  (void)status;
  return ESP_ERR_NOT_SUPPORTED;
}

#endif