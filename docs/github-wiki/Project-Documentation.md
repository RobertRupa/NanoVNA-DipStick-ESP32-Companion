# Documentation index

The project documentation is split into focused pages. Start with the overview, or jump directly to setup, hardware, software, and API details.

## Project overview

- [Project overview](Overview)
  - [Current capabilities and supported hardware](Overview#current-capabilities)
  - [XIAO board specifications](Overview#xiao-board-specifications)
  - [Planned capabilities](Overview#planned-capabilities)
  - [WebGUI screenshots](Overview#webgui-screenshots)
    - [Login and device settings](Overview#login-and-device-settings)
    - [NanoVNA-H4 controls and measurements](Overview#nanovna-h4-controls-and-measurements)
  - [Offline RF wiki](Overview#offline-rf-wiki)
  - [Acknowledgments](Overview#acknowledgments)
  - [Author and license](Overview#author-and-license)

## Build and release

- [Build and release](Build-and-Release)
  - [Release builds](Build-and-Release#release-builds)
  - [Build and publish a release manually](Build-and-Release#build-and-publish-a-release-manually)
  - [Configure and build](Build-and-Release#configure-and-build)
  - [Docker build and test environment](Build-and-Release#docker-build-and-test-environment)
  - [Add a new ESP32 board target](Build-and-Release#add-a-new-esp32-board-target)
  - [ESP-IDF build diagnostics](Build-and-Release#esp-idf-611-build-diagnostics)

## Installation and updates

- [Install and update firmware](Flashing-and-OTA)
  - [First install or recovery over USB](Flashing-and-OTA#first-install-or-recovery-over-usb)
  - [Update over Wi-Fi (OTA)](Flashing-and-OTA#update-over-wi-fi-ota)

## Hardware connection and serial

- [NanoVNA-H4 connection, wiring and serial](H4-Connection-and-Wiring)
  - [STM32 reset, boot and ESP32 module control](H4-Connection-and-Wiring#nanovna-h4-stm32-reset-boot-and-esp32-module-control)
  - [TCP Serial console](H4-Connection-and-Wiring#tcp-serial-console)
  - [Tested NanoVNA-H4 and XIAO wiring](H4-Connection-and-Wiring#tested-wiring-nanovna-h4-and-xiao-esp32-c3c5c6)
  - [NanoVNA-H4 UART connection](H4-Connection-and-Wiring#nanovna-h4-uart-connection)
    - [UART baud rate](H4-Connection-and-Wiring#uart-baud-rate)
    - [SD card file access](H4-Connection-and-Wiring#sd-card-file-access)
  - [ESP32-to-NanoVNA-H4 status protocol](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/blob/main/docs/esp32-h4-status.md)

## WebGUI and API

- [WebGUI and REST API](WebGUI-and-REST-API)
  - [Login and session](WebGUI-and-REST-API#login-and-session)
  - [SD card web applications](WebGUI-and-REST-API#sd-card-web-applications)
  - [Settings and board information](WebGUI-and-REST-API#settings)
  - [Router Wi-Fi setup](WebGUI-and-REST-API#router-wi-fi-setup)
  - [Security considerations](WebGUI-and-REST-API#security-considerations)
  - [REST API reference and endpoints](WebGUI-and-REST-API#rest-api-reference)
    - [SD card file API](WebGUI-and-REST-API#sd-card-file-api)
    - [SD card web application API](WebGUI-and-REST-API#sd-card-web-application-api)
    - [Local WebGUI test adapter](WebGUI-and-REST-API#local-webgui-test-adapter)
  - [API request examples](WebGUI-and-REST-API#request-examples)
    - [SD card file examples](WebGUI-and-REST-API#sd-card-file-examples)

[Back to Wiki home](Home) · [Project repository](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion) · [ESP32 web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/)
