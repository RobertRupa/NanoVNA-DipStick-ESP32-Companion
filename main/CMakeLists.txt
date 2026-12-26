find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(H4_THEME_SYNC_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../tools/sync_h4_themes.py")
set(H4_THEME_TEMPLATE "${CMAKE_CURRENT_LIST_DIR}/webgui.html")
set(H4_THEME_WEBGUI "${CMAKE_CURRENT_BINARY_DIR}/webgui.html")
set(WIKI_GENERATOR "${CMAKE_CURRENT_LIST_DIR}/../tools/generate_wiki_assets.py")
set(WIKI_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../docs/wiki")
set(WIKI_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/wiki-assets")

if(CMAKE_SCRIPT_MODE_FILE)
  file(GLOB_RECURSE WIKI_SOURCE_FILES LIST_DIRECTORIES false
    "${WIKI_SOURCE_DIR}/*"
  )
else()
  file(GLOB_RECURSE WIKI_SOURCE_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES false
    "${WIKI_SOURCE_DIR}/*"
  )
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${WIKI_GENERATOR}" ${WIKI_SOURCE_FILES}
  )
endif()

execute_process(
  COMMAND "${Python3_EXECUTABLE}" "${H4_THEME_SYNC_SCRIPT}"
          --template "${H4_THEME_TEMPLATE}" --output "${H4_THEME_WEBGUI}"
  RESULT_VARIABLE H4_THEME_SYNC_RESULT
  OUTPUT_VARIABLE H4_THEME_SYNC_OUTPUT
  ERROR_VARIABLE H4_THEME_SYNC_ERROR
)
if(NOT H4_THEME_SYNC_RESULT EQUAL 0)
  message(FATAL_ERROR "Unable to sync current NanoVNA-H4 LCD themes: ${H4_THEME_SYNC_ERROR}")
endif()

execute_process(
  COMMAND "${Python3_EXECUTABLE}" "${WIKI_GENERATOR}"
          --source-root "${WIKI_SOURCE_DIR}" --output-dir "${WIKI_GENERATED_DIR}"
  RESULT_VARIABLE WIKI_ASSET_GENERATE_RESULT
  OUTPUT_VARIABLE WIKI_ASSET_GENERATE_OUTPUT
  ERROR_VARIABLE WIKI_ASSET_GENERATE_ERROR
)
if(NOT WIKI_ASSET_GENERATE_RESULT EQUAL 0)
  message(FATAL_ERROR "Unable to generate embedded wiki assets: ${WIKI_ASSET_GENERATE_ERROR}")
endif()
include("${WIKI_GENERATED_DIR}/wiki_assets.cmake")

idf_component_register(
  SRCS "main.c" "auth.c" "battery_monitor.c" "captive_dns.c" "captive_http_policy.c" "captive_portal.c" "command_validation.c" "dipstick_service.c" "h4_status_protocol.c" "h4_status_reporter.c" "mcp_server.c" "mcp_settings.c" "sd_file_protocol.c" "sd_file_transfer.c" "serial_console.c" "serial_console_protocol.c" "serial_console_settings.c" "stm32_bootloader.c" "stm32_control.c" "uart_bridge.c" "uart_console_ring_buffer.c" "uart_response_terminator.c" "web_server.c" "wiki_server.c" "wifi_config.c" "wifi_manager.c" "xiao_c5_user_led.c" "${WIKI_ASSET_SOURCE}"
  INCLUDE_DIRS "."
  EMBED_TXTFILES "${H4_THEME_WEBGUI}" "${CMAKE_CURRENT_LIST_DIR}/dipdesk.html" ${WIKI_ASSET_EMBED_FILES}
  PRIV_REQUIRES espressif__cjson
  REQUIRES app_update esp_adc esp_app_format esp_driver_gpio esp_driver_uart esp_driver_usb_serial_jtag esp_event esp_http_server esp_hw_support esp_netif esp_system esp_timer esp_wifi lwip mdns mbedtls nvs_flash spi_flash
)

add_custom_target(sync_h4_themes
  COMMAND "${Python3_EXECUTABLE}" "${H4_THEME_SYNC_SCRIPT}"
          --template "${H4_THEME_TEMPLATE}" --output "${H4_THEME_WEBGUI}"
  BYPRODUCTS "${H4_THEME_WEBGUI}"
  COMMENT "Syncing current LCD themes from NanoVNA-DipStick"
  VERBATIM
)
add_dependencies(${COMPONENT_LIB} sync_h4_themes)
