idf_component_register(
  SRCS "main.c" "auth.c" "captive_dns.c" "captive_http_policy.c" "captive_portal.c" "command_validation.c" "dipstick_service.c" "stm32_bootloader.c" "stm32_control.c" "uart_bridge.c" "web_server.c" "wifi_config.c" "wifi_manager.c"
  INCLUDE_DIRS "."
  EMBED_TXTFILES "webgui.html"
  PRIV_REQUIRES espressif__cjson
  REQUIRES app_update esp_app_format esp_driver_gpio esp_driver_uart esp_event esp_http_server esp_netif esp_system esp_timer esp_wifi lwip mdns mbedtls nvs_flash
)
