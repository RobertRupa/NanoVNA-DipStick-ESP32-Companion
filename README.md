# NanoVNA DipStick Companion

## Current capabilities

The Companion runs on XIAO ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 boards. It adds Wi-Fi, an authenticated WebGUI and REST API, OTA updates, an offline RF wiki, and a UART bridge to the NanoVNA-H4; the H4 performs the RF measurements, and available tools depend on its firmware capabilities. With matching H4 DTAPI support, the WebGUI can list and download files from the H4 SD card and import Wi-Fi credentials plus a persistent ESP32 UART baud rate from `ESP32.INI`.

After signing in to the Companion WebGUI, select **DipDesk** in the top navigation or open [`/dipdesk`](http://dipstick.local/dipdesk) directly for the embedded DipDesk-style measurement workbench. This is a Companion port inspired by the [original DipDesk project](https://github.com/myqrplife/DipDesk); it reuses the authenticated H4 API for S11 scans and charts, calibrated antenna trim guidance, logarithmic multi-band SWR comparisons, live tune, S21/filter and choke checks, cable loss normalized by length, coax velocity-factor estimation from a known length, saved results, calibration, S1P/CSV export, and local Touchstone references with S21 phase plots for S2P files.

Install or update the ESP32 firmware with the [web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/). Compatibility, setup, wiring, security, build, and API documentation is in the [project GitHub Wiki](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki), including the [full project documentation](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki/Project-Documentation). The firmware source is in the [project repository](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion).

## XIAO ESP32-C5 power and battery monitoring

For live H4 battery-voltage readings, connect the NanoVNA-H4's switched battery-level `VCC` to the XIAO ESP32-C5 `BAT+` pad and connect `GND` to `GND`. On the H4 revision described in the [wiring guide](docs/github-wiki/H4-Connection-and-Wiring.md#power-options-and-c5-battery-monitoring), `VCC` follows the analyzer's battery through its power switch, so the XIAO powers on and off with the H4. The C5's battery-sense circuit can then report pack voltage in the WebGUI; charging state is not exposed to the ESP32. Verify the H4 and XIAO board revisions, polarity, and voltage before wiring. Do not apply 5 V to `BAT+` or connect multiple power sources together unless the board power paths are confirmed safe.

`VUSB` is the XIAO's USB/5 V input and is a different supply path; connecting H4 battery-level `VCC` to `VUSB` does not make it a regulated 5 V source, so verify the input voltage is suitable for the exact XIAO revision. If a verified `VCC`-to-`VUSB` setup has brief voltage dips, a suitable capacitor close to the XIAO may help, but it cannot correct an out-of-range voltage or an undersized source. A regulated 5 V supply from the H4's U3 `+5 V` output may be an alternative after verifying the exact revision and available current. Seeed's [XIAO ESP32-C5 battery instructions](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/#battery-usage) describe the onboard voltage-sense circuit.

## Planned capabilities

The following are planned and are not implemented in the current firmware:

- GPS and magnetometer support on the ESP32.
- Measurement logging.
- Bluetooth Serial and companion-app support.
- A small language model on newer ESP32 hardware, focused on NanoVNA-H4, radio, and ESP32 topics.
- Support for custom applications, such as a metal detector.

## WebGUI screenshots

These captures cover login, Settings, the main control view, and measurement and H4 panels. Some values are examples and vary with the connected board and NanoVNA-H4; the Board info capture shows an ESP32-C5. Analysis charts are empty until a scan or measurement is run.

**Login and device settings**

![WebGUI login page with the username field and password field](docs/screenshots/live-webgui/login.png)

![Settings overview with Board info, Wi-Fi, ESP32 firmware OTA, and Serial panels](docs/screenshots/live-webgui/settings-overview.png)

![Board info panel showing example ESP32-C5 hardware, firmware, memory, and partition information](docs/screenshots/live-webgui/board-info.png)

![Wi-Fi settings with network scan, router SSID, and password controls](docs/screenshots/live-webgui/wifi-settings.png)

![ESP32 firmware OTA panel with its image selector and upload control](docs/screenshots/live-webgui/ota-upload.png)

Board info values are live device data and differ by target and firmware version.

**NanoVNA-H4 controls and measurements**

![Main DipStick control view with band selection and the available measurement and H4 panels](docs/screenshots/webgui-dipstick-controls.png)

![Band profile, ITU region, operating mode, sweep range, and multi-scan controls](docs/screenshots/live-webgui/band-region-mode.png)

![Antenna Check panel with SWR, Smith S11, and resistance and reactance charts](docs/screenshots/live-webgui/antenna-check-charts.png)

![Measurement charts area before a scan is run](docs/screenshots/webgui-measurement-charts.png)

![Tune panel with its target frequency control](docs/screenshots/live-webgui/tune.png)

![Calibration wizard with range selection and calibration-step controls](docs/screenshots/live-webgui/calibration-wizard.png)

![Cable Check panel for measuring cable loss](docs/screenshots/live-webgui/cable-check.png)

![Coax Test controls for open-end and short-end measurements](docs/screenshots/live-webgui/coax-test.png)

![Saved Results table when no H4 results have been saved](docs/screenshots/live-webgui/saved-results.png)

![DipStick chart selector, frequency range, point count, and empty chart area](docs/screenshots/webgui-dipstick-charts.png)

![Advanced H4 tools advertised by the connected H4 firmware](docs/screenshots/webgui-advanced-h4-tools.png)

![DipStick configuration panel showing the temporary response that another NanoVNA operation is in progress](docs/screenshots/webgui-dipstick-configuration.png)

The DipStick configuration capture shows a transient busy response rather than loaded settings; it is not the normal configuration view. Actions such as scanning, calibration, saving results, or changing settings are not performed just to capture these screenshots.

## Offline RF wiki

Open the **Wiki** link in the WebGUI or browse directly to `/wiki/` on the device (for example, `http://192.168.4.1/wiki/` on the setup access point or `http://dipstick.local/wiki/` on a network that supports mDNS). This separate wiki is embedded in the firmware, so its articles and SVG illustrations remain available without internet access. It includes guides to NanoVNA DipStick and Companion, RF fundamentals, antennas, NanoVNA-H4 measurements, cables, troubleshooting, safety, and regulations. Navigation and search run locally in the browser, and the wiki follows the theme selected in the WebGUI. Its modular HTML, CSS, JS, and media sources are under [`docs/wiki/`](docs/wiki/).

## Acknowledgments

Thanks to [HamRadioDude](https://github.com/HamRadioDude) for the NanoVNA-DipStick project and support for this companion firmware, and to [thyamarkos](https://github.com/thyamarkos) for their work and support on NanoVNA-DipStick, including the [open pull requests](https://github.com/HamRadioDude/NanoVNA-DipStick/pulls?q=is%3Apr+state%3Aopen+author%3Athyamarkos).

## Author and license

Copyright (C) 2026 [Robert Rupa](https://github.com/RobertRupa).

This project is licensed under the GNU General Public License v3.0. See [LICENSE](LICENSE) for the full license text.
