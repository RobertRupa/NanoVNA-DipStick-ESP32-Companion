#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "auth.h"
#include "battery_monitor.h"
#include "h4_status_reporter.h"
#include "serial_console.h"
#include "stm32_control.h"
#include "uart_bridge.h"
#include "wifi_manager.h"
#include "web_server.h"
#include "xiao_c5_user_led.h"

static const char *TAG = "dipstick";

void app_main(void)
{
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);

#if CONFIG_IDF_TARGET_ESP32C5
  err = xiao_c5_user_led_init();
  if (err != ESP_OK)
    ESP_LOGW(TAG, "XIAO C5 user LED unavailable: %s", esp_err_to_name(err));

  err = battery_monitor_init();
  if (err != ESP_OK)
    ESP_LOGW(TAG, "Battery monitor unavailable: %s", esp_err_to_name(err));
#endif

  ESP_ERROR_CHECK(dipstick_auth_init());
  ESP_ERROR_CHECK(serial_console_init());
  ESP_ERROR_CHECK(stm32_control_init());
  err = wifi_manager_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Wi-Fi manager startup failed: %s", esp_err_to_name(err));
    return;
  }
  ESP_ERROR_CHECK(uart_bridge_init());
  ESP_ERROR_CHECK(serial_console_start());
  ESP_ERROR_CHECK(web_server_start());
  ESP_ERROR_CHECK(h4_status_reporter_start());
}
