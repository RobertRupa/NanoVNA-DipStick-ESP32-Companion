#include "xiao_c5_user_led.h"

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32C5

#include "driver/gpio.h"

#define USER_LED_GPIO GPIO_NUM_27
#define USER_LED_ON_LEVEL 0
#define USER_LED_OFF_LEVEL 1

static bool initialized;
static bool led_enabled;

esp_err_t xiao_c5_user_led_init(void)
{
  if (initialized)
    return ESP_OK;

  const gpio_config_t config = {
    .pin_bit_mask = 1ULL << USER_LED_GPIO,
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  esp_err_t err = gpio_config(&config);
  if (err != ESP_OK)
    return err;

  err = gpio_set_level(USER_LED_GPIO, USER_LED_OFF_LEVEL);
  if (err != ESP_OK)
    return err;

  led_enabled = false;
  initialized = true;
  return ESP_OK;
}

esp_err_t xiao_c5_user_led_set(bool enabled)
{
  if (!initialized)
    return ESP_ERR_INVALID_STATE;

  esp_err_t err = gpio_set_level(USER_LED_GPIO,
                                 enabled ? USER_LED_ON_LEVEL : USER_LED_OFF_LEVEL);
  if (err == ESP_OK)
    led_enabled = enabled;
  return err;
}

esp_err_t xiao_c5_user_led_get(bool *enabled)
{
  if (enabled == NULL)
    return ESP_ERR_INVALID_ARG;
  if (!initialized)
    return ESP_ERR_INVALID_STATE;

  *enabled = led_enabled;
  return ESP_OK;
}

#else

esp_err_t xiao_c5_user_led_init(void)
{
  return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t xiao_c5_user_led_set(bool enabled)
{
  (void)enabled;
  return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t xiao_c5_user_led_get(bool *enabled)
{
  (void)enabled;
  return ESP_ERR_NOT_SUPPORTED;
}

#endif