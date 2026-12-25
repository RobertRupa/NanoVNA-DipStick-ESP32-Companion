#include "stm32_control.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "stm32_control";
static SemaphoreHandle_t control_mutex;
static bool control_enabled;
#if CONFIG_DIPSTICK_STM32_BOOT0_GPIO >= 0 && CONFIG_DIPSTICK_STM32_NRST_GPIO >= 0
static bool control_gpios_initialized;
#endif

#if CONFIG_DIPSTICK_STM32_NRST_ACTIVE_LOW
#define STM32_NRST_ASSERT_LEVEL 0
#define STM32_NRST_RELEASE_LEVEL 1
#define STM32_NRST_GPIO_MODE GPIO_MODE_OUTPUT_OD
#define STM32_NRST_PULLUP GPIO_PULLUP_ENABLE
#else
#define STM32_NRST_ASSERT_LEVEL 1
#define STM32_NRST_RELEASE_LEVEL 0
#define STM32_NRST_GPIO_MODE GPIO_MODE_OUTPUT
#define STM32_NRST_PULLUP GPIO_PULLUP_DISABLE
#endif

static esp_err_t initialize_control_gpios(void);

bool stm32_control_available(void)
{
  return control_enabled;
}

esp_err_t stm32_control_init(void)
{
  int boot0_gpio = CONFIG_DIPSTICK_STM32_BOOT0_GPIO;
  int nrst_gpio = CONFIG_DIPSTICK_STM32_NRST_GPIO;

  if (boot0_gpio == -1 && nrst_gpio == -1) {
    ESP_LOGI(TAG, "STM32 BOOT0/NRST control is disabled");
    return ESP_OK;
  }
  if (boot0_gpio < 0 || nrst_gpio < 0 || boot0_gpio == nrst_gpio ||
      boot0_gpio == CONFIG_DIPSTICK_UART_TX_GPIO ||
      boot0_gpio == CONFIG_DIPSTICK_UART_RX_GPIO ||
      nrst_gpio == CONFIG_DIPSTICK_UART_TX_GPIO ||
      nrst_gpio == CONFIG_DIPSTICK_UART_RX_GPIO ||
      !GPIO_IS_VALID_OUTPUT_GPIO(boot0_gpio) ||
      !GPIO_IS_VALID_OUTPUT_GPIO(nrst_gpio)) {
    ESP_LOGE(TAG, "Invalid or conflicting STM32 control GPIO configuration");
    return ESP_ERR_INVALID_ARG;
  }

  esp_err_t err = initialize_control_gpios();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to initialize STM32 control GPIOs: %s",
             esp_err_to_name(err));
    return err;
  }

  control_mutex = xSemaphoreCreateMutex();
  if (control_mutex == NULL)
    return ESP_ERR_NO_MEM;

  control_enabled = true;
  ESP_LOGI(TAG,
           "STM32 BOOT0/NRST control available on GPIO%d/GPIO%d",
           boot0_gpio, nrst_gpio);
  return ESP_OK;
}

static esp_err_t initialize_control_gpios(void)
{
#if CONFIG_DIPSTICK_STM32_BOOT0_GPIO >= 0 && CONFIG_DIPSTICK_STM32_NRST_GPIO >= 0
  if (control_gpios_initialized)
    return ESP_OK;

  const gpio_num_t boot0_gpio = CONFIG_DIPSTICK_STM32_BOOT0_GPIO;
  const gpio_num_t nrst_gpio = CONFIG_DIPSTICK_STM32_NRST_GPIO;
  esp_err_t err = gpio_set_level(boot0_gpio, 0);
  if (err == ESP_OK)
    err = gpio_set_level(nrst_gpio, STM32_NRST_RELEASE_LEVEL);
  if (err != ESP_OK)
    return err;

  const gpio_config_t boot0_config = {
    .pin_bit_mask = 1ULL << boot0_gpio,
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_ENABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  const gpio_config_t nrst_config = {
    .pin_bit_mask = 1ULL << nrst_gpio,
    .mode = STM32_NRST_GPIO_MODE,
    .pull_up_en = STM32_NRST_PULLUP,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
  };
  err = gpio_config(&boot0_config);
  if (err == ESP_OK)
    err = gpio_config(&nrst_config);
  if (err != ESP_OK)
    return err;

  /* Leave the STM32 in its application mode with NRST released. */
  err = gpio_set_level(boot0_gpio, 0);
  if (err == ESP_OK)
    err = gpio_set_level(nrst_gpio, STM32_NRST_RELEASE_LEVEL);
  if (err != ESP_OK) {
    gpio_set_level(nrst_gpio, STM32_NRST_RELEASE_LEVEL);
    gpio_set_level(boot0_gpio, 0);
    return err;
  }

  control_gpios_initialized = true;
  return ESP_OK;
#else
  return ESP_ERR_NOT_SUPPORTED;
#endif
}

static esp_err_t reset_stm32(bool enter_bootloader)
{
  if (!control_enabled)
    return ESP_ERR_NOT_SUPPORTED;
  if (xSemaphoreTake(control_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
    return ESP_ERR_TIMEOUT;

  const gpio_num_t boot0_gpio = CONFIG_DIPSTICK_STM32_BOOT0_GPIO;
  const gpio_num_t nrst_driver_gpio = CONFIG_DIPSTICK_STM32_NRST_GPIO;
  esp_err_t err = initialize_control_gpios();
  if (err == ESP_OK)
    err = gpio_set_level(nrst_driver_gpio, STM32_NRST_ASSERT_LEVEL);
  if (err == ESP_OK) {
    err = gpio_set_level(boot0_gpio, enter_bootloader ? 1 : 0);
  }
  if (err == ESP_OK) {
    vTaskDelay(pdMS_TO_TICKS(100));
    err = gpio_set_level(nrst_driver_gpio, STM32_NRST_RELEASE_LEVEL);
  }
  if (err == ESP_OK) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }

  if (err != ESP_OK) {
    gpio_set_level(nrst_driver_gpio, STM32_NRST_RELEASE_LEVEL);
    gpio_set_level(boot0_gpio, 0);
  }
  /* Keep the selected BOOT0 level until an explicit reset changes modes. */
  xSemaphoreGive(control_mutex);
  return err;
}

esp_err_t stm32_control_enter_bootloader(void)
{
  return reset_stm32(true);
}

esp_err_t stm32_control_reset_to_application(void)
{
  return reset_stm32(false);
}