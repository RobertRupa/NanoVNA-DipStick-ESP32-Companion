# Project overview

> **Install or update XIAO ESP32 firmware without a local toolchain:** open the
> [ESP32 web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/)
> in Chrome or Edge.
>
> - **First install or recovery:** connect the XIAO board over USB and follow
>   the flasher's prompts.
> - **OTA update:** if Companion firmware is already running, choose **Wi-Fi
>   firmware update (OTA)** in the flasher, open `http://dipstick.local/` (or the
>   device's address), log in with the WebGUI credentials, and select the raw
>   application `.bin` for the matching ESP32 variant. The browser may ask
>   permission to access the local network. The flasher works from different
>   web origins or local IP addresses, but device authentication is still
>   required. OTA uses plain HTTP, so use it only on a trusted network. Releases
>   predating this integration must first be updated once through the device
>   WebGUI or USB.

The ESP32 firmware source, release builds, and browser installer live in the
[NanoVNA-DipStick-ESP32-Companion repository](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion).

## Current capabilities

The Companion runs on XIAO ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 boards.
It adds Wi-Fi, an authenticated WebGUI and REST API, OTA updates, an offline RF
wiki, and a UART bridge to the NanoVNA-H4; the NanoVNA-H4 performs the RF measurements,
and the available measurement tools depend on its firmware capabilities. See
[Companion features and operation](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/blob/main/docs/wiki/topics/dipstick/sections/companion.html)
for compatibility, setup, available tools, security notes, and measurement
limits.

### XIAO board specifications

The processor, wireless, and memory values below describe the Seeed boards.
This firmware enables PSRAM on C5 (Quad, 40 MHz) and S3 (Octal, 80 MHz);
the listed radio capabilities do not imply that the firmware uses every feature.

| Board / IDF target | Processor | Wireless connectivity | Memory |
| --- | --- | --- | --- |
| XIAO ESP32-C5 / `esp32c5` | ESP32-C5 RISC-V 32-bit @ 240 MHz | 2.4 GHz and 5 GHz dual-band Wi-Fi 6, Bluetooth 5 (LE) | 8 MB PSRAM, 8 MB flash |
| XIAO ESP32-S3 / `esp32s3` | ESP32R8N8 32-bit dual-core Xtensa LX7 @ 240 MHz | 2.4 GHz Wi-Fi, Bluetooth 5 (LE) | 8 MB PSRAM, 8 MB flash |
| XIAO ESP32-C3 / `esp32c3` | ESP32-C3 32-bit RISC-V @ 160 MHz | 2.4 GHz Wi-Fi, Bluetooth 5 (LE) | 400 KB SRAM, 4 MB flash |
| XIAO ESP32-C6 / `esp32c6` | ESP32-C6 32-bit RISC-V @ 160 MHz | 2.4 GHz Wi-Fi 6, Bluetooth 5 (LE) | 512 KB SRAM, 4 MB flash |

Specifications: [Seeed Studio XIAO ESP32-C5 getting started](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started).

- Provides a WPA2 setup/recovery access point, saved router Wi-Fi connections,
  and mDNS discovery.
- Offers an authenticated WebGUI and REST API, plus ESP32 firmware updates over
  Wi-Fi (OTA).
- Connects to the NanoVNA-H4 over configurable UART pins. The WebGUI provides
  capability-driven band and mode selection; single- and multi-band scans;
  charts and tuning; calibration; Cable Check and Coax Test; saved-result
  comparison; and advanced NanoVNA-H4 tools.
- Provides a configurable ESP32-to-NanoVNA-H4 UART rate. It defaults to
  `921600` baud when no rate is saved, offers 24 values from `300` to
  `3000000`, saves rates selected in the WebGUI across restarts, and lets direct
  REST API calls persist a selected rate with `"persist":true`. Configure the
  analyzer to use the same rate; see [UART baud rate and connection
  details](H4-Connection-and-Wiring#uart-baud-rate).
- With a supported SD card and NanoVNA-H4 firmware that includes the
  `DTAPI/1` file service and SD assets support, provides authenticated SD
  directory browsing, file download, and upload up to 8 MiB. The card stays
  attached to the NanoVNA-H4; overwriting a file requires confirmation. See
  [SD card file access](H4-Connection-and-Wiring#sd-card-file-access) and the
  [file API reference and examples](WebGUI-and-REST-API#sd-card-file-api).
- Supports STM32F303 boot-mode, reset, and firmware-management operations when
  its control GPIOs are configured. The NanoVNA-H4 firmware also provides a persistent
  **Enable ESP32 module** setting.
- Includes an offline RF wiki at `/wiki/`, with topic navigation, local search,
  illustrations, and a theme inherited from the WebGUI. Its content is embedded
  in the firmware and does not require an internet connection.
- Provides **Settings → Board info** with chip, firmware, uptime, reset, heap,
  PSRAM, UART, and partition details. Resource bars show CPU clock relative to
  the chip maximum, heap usage, and each partition's share of flash capacity;
  they do not represent instantaneous CPU load or firmware bytes used.
- Sends Wi-Fi mode, quantized signal strength, and serial activity/source to the
  NanoVNA-H4 as `dtapi status <wifi-mode> <rssi-percent> <idle|busy> <source>`
  after at least 15 seconds without other UART activity or a prior status
  report; state changes during that interval are coalesced, and an unchanged
  status is refreshed after 25 seconds without a successful report. The
  Companion implements the sender only; use NanoVNA-H4 firmware with the matching DTAPI
  receiver. See [the status protocol
  specification](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/blob/main/docs/esp32-h4-status.md).

**NanoVNA-H4 firmware prerequisite:** NanoVNA-H4 operation requires firmware
firmware build containing the changes in
[HamRadioDude/NanoVNA-DipStick PR #443](https://github.com/HamRadioDude/NanoVNA-DipStick/pull/443),
in addition to the ESP32 Companion firmware. The Companion ESP32 image does not
replace or update the NanoVNA-H4 firmware.

**Default WebGUI credentials:** username `dipstick`, password `dipstick`.
These are separate from the Wi-Fi setup access point password, which also
defaults to `dipstick` and can be changed independently in the Companion
settings.

## Planned capabilities

The following are planned and are not implemented in the current firmware:

- GPS and magnetometer support on the ESP32.
- Measurement logging.
- Bluetooth Serial and companion-app support.
- A small language model on newer ESP32 hardware, focused on NanoVNA-H4, radio,
  and ESP32 topics.
- Support for custom applications, such as a metal detector.

## WebGUI screenshots

The following captures cover the login page, Settings, the main control view,
and the available measurement and NanoVNA-H4 panels. Some values are examples and vary
with the connected board and NanoVNA-H4; the Board info capture shows an
ESP32-C5. Analysis charts are empty until a scan or measurement is run.

### Login and device settings

![WebGUI login page with the username field and password field](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/login.png)

![Settings overview with Board info, Wi-Fi, ESP32 firmware OTA, and Serial panels](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/settings-overview.png)

![Board info panel showing example ESP32-C5 hardware, firmware, memory, and partition information](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/board-info.png)

![Wi-Fi settings with network scan, router SSID, and password controls](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/wifi-settings.png)

![ESP32 firmware OTA panel with its image selector and upload control](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/ota-upload.png)

Board info values are live device data and differ by target and firmware
version.

### NanoVNA-H4 controls and measurements

![Main DipStick control view with band selection and the available measurement and NanoVNA-H4 panels](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/webgui-dipstick-controls.png)

![Band profile, ITU region, operating mode, sweep range, and multi-scan controls](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/band-region-mode.png)

![Antenna Check panel with SWR, Smith S11, and resistance and reactance charts](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/antenna-check-charts.png)

![Measurement charts area before a scan is run](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/webgui-measurement-charts.png)

![Tune panel with its target frequency control](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/tune.png)

![Calibration wizard with range selection and calibration-step controls](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/calibration-wizard.png)

![Cable Check panel for measuring cable loss](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/cable-check.png)

![Coax Test controls for open-end and short-end measurements](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/coax-test.png)

![Saved Results table when no NanoVNA-H4 results have been saved](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/live-webgui/saved-results.png)

![DipStick chart selector, frequency range, point count, and empty chart area](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/webgui-dipstick-charts.png)

![Advanced NanoVNA-H4 tools advertised by the connected NanoVNA-H4 firmware](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/webgui-advanced-h4-tools.png)

![DipStick configuration panel showing the temporary response that another NanoVNA operation is in progress](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/docs/screenshots/webgui-dipstick-configuration.png)

The DipStick configuration capture shows a transient busy response rather than
loaded settings; it is not the normal configuration view. Actions such as
scanning, calibration, saving results, or changing settings are not performed
just to capture these screenshots.

## Offline RF wiki

Open the **Wiki** link in the WebGUI or browse directly to `/wiki/` on the
device (for example, `http://192.168.4.1/wiki/` on the setup access point or
`http://dipstick.local/wiki/` on a network that supports mDNS). The wiki is
part of the firmware, so its articles and SVG illustrations remain available
without internet access. It includes guides to NanoVNA DipStick and Companion,
RF fundamentals, antennas, NanoVNA-H4 measurements, cables, troubleshooting,
safety, and regulations. Navigation and search run locally in the browser, and
the wiki follows the theme selected in the WebGUI. The modular HTML, CSS, JS,
and media sources are under [`docs/wiki/`](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/tree/main/docs/wiki/).

## Acknowledgments

Thanks to [HamRadioDude](https://github.com/HamRadioDude) for the NanoVNA-DipStick
project and support for this companion firmware, and to
[thyamarkos](https://github.com/thyamarkos) for their work and support on
NanoVNA-DipStick, including the [open pull requests](https://github.com/HamRadioDude/NanoVNA-DipStick/pulls?q=is%3Apr+state%3Aopen+author%3Athyamarkos).

## Author and license

Copyright (C) 2026 [Robert Rupa](https://github.com/RobertRupa).

This project is licensed under the GNU General Public License v3.0. See
[LICENSE](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/blob/main/LICENSE) for the full license text.
