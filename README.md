# NanoVNA DipStick Companion

## Current capabilities

The Companion runs on XIAO ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 boards. It adds Wi-Fi, an authenticated WebGUI and REST API, OTA updates, an offline RF wiki, and a UART bridge to the NanoVNA-H4; the NanoVNA-H4 performs the RF measurements, and available tools depend on its firmware capabilities. With compatible NanoVNA-H4 DTAPI/1 firmware and SD assets, the WebGUI can browse, download, and upload files on the analyzer's SD card. STM32 firmware can be uploaded through the authenticated WebGUI when the board's bootloader controls are available.

After signing in to the Companion WebGUI, select **DipDesk** in the top navigation or open [`/dipdesk`](http://dipstick.local/dipdesk) directly for the embedded DipDesk-style measurement workbench. This is a Companion port inspired by the [original DipDesk project](https://github.com/myqrplife/DipDesk); it reuses the authenticated NanoVNA-H4 API for S11 scans and charts, calibrated antenna trim guidance, logarithmic multi-band SWR comparisons, live tune, S21/filter and choke checks, cable loss normalized by length, coax velocity-factor estimation from a known length, saved results, calibration, S1P/CSV export, and local Touchstone references with S21 phase plots for S2P files.

Install or update the ESP32 firmware with the [web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/). Compatibility, setup, wiring, security, build, and API documentation is in the [project GitHub Wiki](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki), including the [full project documentation](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki/Project-Documentation). The firmware source is in the [project repository](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion).

## NanoVNA-H4 UART baud rate

The ESP32-to-NanoVNA-H4 UART defaults to `921600` baud when no baud rate has been saved. The authenticated WebGUI offers 24 supported rates: `300`, `600`, `1200`, `2400`, `4800`, `9600`, `14400`, `19200`, `28800`, `38400`, `57600`, `76800`, `115200`, `230400`, `460800`, `500000`, `576000`, `921600`, `1000000`, `1152000`, `1500000`, `2000000`, `2500000`, and `3000000` baud. A rate changed in the WebGUI is saved to ESP32 NVS and restored across restarts. Direct REST API changes are temporary by default; `POST /api/v1/uart/baud` saves a selected rate across restarts when passed `{"persist":true}`. Configure the NanoVNA-H4 to use the same rate; changing the ESP32 setting does not change the analyzer's setting.

## NanoVNA-H4 SD card files

The authenticated WebGUI's **NanoVNA-H4 SD card files** panel lists directories and files on the analyzer's SD card, downloads files, and uploads files up to 8 MiB. Open the panel in the WebGUI to browse folders, select a file to download, or choose a local file to upload into the current folder. Uploading an existing path requires explicit overwrite confirmation. Transfers use the analyzer's `DTAPI/1` framed file service and do not access an SD card attached to the ESP32; this interface does not format the card or delete files.

This feature requires a supported SD card in the NanoVNA-H4 and analyzer firmware built with the `dtapi file` service and SD assets support (the documented build enables `DTAPI=1 SD_ASSETS=1`). See [NanoVNA-H4 connection and serial](docs/github-wiki/H4-Connection-and-Wiring.md#sd-card-file-access) for firmware/build prerequisites and [WebGUI and REST API](docs/github-wiki/WebGUI-and-REST-API.md#sd-card-file-examples) for authenticated API examples and limits.

## NanoVNA-H4 status updates

The ESP32 reports Wi-Fi mode, signal strength, and serial activity to compatible NanoVNA-H4 firmware through the `dtapi status` receiver. State changes are coalesced and sent after at least 15 seconds without UART activity; if the status stays unchanged, it is refreshed 25 seconds after the last successful report, provided the UART has also been idle for 15 seconds. This requires NanoVNA-H4 firmware with the matching DTAPI receiver. See the [status protocol specification](docs/esp32-h4-status.md) for field meanings and timing details.

## Optional MCP server

Firmware with NanoVNA-H4 DipStick (`DTAPI/1`) support includes an MCP Streamable HTTP server at `http://<device-address>/mcp`. It is **disabled by default**. Enable it in the authenticated WebGUI **Settings → MCP**, generate a separate Bearer key, and configure an HTTP MCP client to send `Authorization: Bearer <key>`; MCP clients must be configured manually because this static key does not provide OAuth discovery. The WebGUI session token is not the MCP key.

The single-message JSON transport supports `initialize`, `ping`, `tools/list`, and `tools/call` over `POST`; `GET /mcp` returns `405`, and the server does not keep sessions or stream SSE. The `tools/list` catalog follows capabilities reported by NanoVNA-H4 (call `get_device_capabilities` first if only that tool is listed):

| Tool | Arguments and effect |
| --- | --- |
| `get_device_capabilities` | `{}`; reads selection, calibration state, feature flags, bands, regions, modes, and advanced actions. |
| `scan` | Required `band_id`, `region_id`, and `mode_id` from NanoVNA-H4 capabilities; optional `points` (2–201, default 201) and paired `start_hz`/`stop_hz` (integer Hz, 50 kHz–3 GHz, within the advertised band); changes the NanoVNA-H4 selection and measures, but does not save. |
| `tune` | `frequency_hz` (integer Hz, 50,000–3,000,000,000); measures at one frequency. |
| `calibration` | `action`: `status`, `begin`, `open`, `short`, `load`, or `abort`; `begin` requires `range` 0–3. Every non-`status` action requires `confirm:true`; connect the requested OPEN/SHORT/LOAD standard to PORT 1 before its step. Changes calibration state/data. |
| `cable_check` | `{}`; runs Cable Check and returns delay in ps, loss in dB, and its frequency points. |
| `coax_test` | `action` is `open` or `short`; measure the same cable with both terminations. |
| `saved_results` | `action` is `list`, `get`, `compare`, `save`, or `delete`; IDs are 1–65535. `get` needs `sequence`; `compare` needs distinct `sequence` and `other_sequence`; `delete` needs `sequence`. `save` stores the current valid analysis and `delete` removes a stored result; both require `confirm:true`. |
| `get_h4_configuration`, `set_h4_configuration` | Read supported settings; updates require an advertised field (`theme`, `brightness`, `screen`, `jog`, `reference`, `region`, `generator`, `connection`, or `serial_speed`), an unsigned 32-bit `value`, and `confirm:true`; NanoVNA-H4 persists the setting. |
| `run_advanced` | Only actions advertised by NanoVNA-H4: `swr`, `smith`, `rx`, `loss`, `filter`, or `choke`. Chart actions and `filter` require `start_hz`, `stop_hz` (integer Hz, 50 kHz–3 GHz), and `points` (2–201); `choke` takes only `action`. Runs a measurement but does not save. |

The exact allowed browser `Origin` values are configured one per line in **Settings → MCP**; wildcards and paths are not accepted. An empty list rejects browser Origins, while native clients without an `Origin` header may connect with the key. Key reads reveal only whether one is configured; generation or rotation shows a new key once, and rotation invalidates the old key. HTTP is unencrypted and NVS encryption is not enabled by this project, so use MCP only on a trusted local network. The MCP catalog does not expose an unrestricted UART command or STM32 reset, bootloader, or firmware-update operations. See [WebGUI and REST API](docs/github-wiki/WebGUI-and-REST-API.md#mcp-server) for client and transport details.

## XIAO ESP32-C5 power and battery monitoring

For live NanoVNA-H4 battery-voltage readings, connect the NanoVNA-H4's switched battery-level `VCC` to the XIAO ESP32-C5 `BAT+` pad and connect `GND` to `GND`. On the NanoVNA-H4 revision described in the [wiring guide](docs/github-wiki/H4-Connection-and-Wiring.md#power-options-and-c5-battery-monitoring), `VCC` follows the analyzer's battery through its power switch, so the XIAO powers on and off with the NanoVNA-H4. The C5's battery-sense circuit can then report pack voltage in the WebGUI; charging state is not exposed to the ESP32. Verify the NanoVNA-H4 and XIAO board revisions, polarity, and voltage before wiring. Do not apply 5 V to `BAT+` or connect multiple power sources together unless the board power paths are confirmed safe.

`VUSB` is the XIAO's USB/5 V input and is a different supply path; connecting NanoVNA-H4 battery-level `VCC` to `VUSB` does not make it a regulated 5 V source, so verify the input voltage is suitable for the exact XIAO revision. If a verified `VCC`-to-`VUSB` setup has brief voltage dips, a suitable capacitor close to the XIAO may help, but it cannot correct an out-of-range voltage or an undersized source. A regulated 5 V supply from the NanoVNA-H4's U3 `+5 V` output may be an alternative after verifying the exact revision and available current. Seeed's [XIAO ESP32-C5 battery instructions](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/#battery-usage) describe the onboard voltage-sense circuit.

## Planned capabilities

The following are planned and are not implemented in the current firmware:

- GPS and magnetometer support on the ESP32.
- Measurement logging.
- Bluetooth Serial and companion-app support.
- A small language model on newer ESP32 hardware, focused on NanoVNA-H4, radio, and ESP32 topics.
- Support for custom applications, such as a metal detector.

## WebGUI screenshots

These captures cover login, Settings, the main control view, and measurement and NanoVNA-H4 panels. Some values are examples and vary with the connected board and NanoVNA-H4; the Board info capture shows an ESP32-C5. Analysis charts are empty until a scan or measurement is run.

**Login and device settings**

![WebGUI login page with the username field and password field](docs/screenshots/live-webgui/login.png)

![Settings overview with Board info, Wi-Fi, ESP32 firmware OTA, and Serial panels](docs/screenshots/live-webgui/settings-overview.png)

![Board info panel showing example ESP32-C5 hardware, firmware, memory, and partition information](docs/screenshots/live-webgui/board-info.png)

![Wi-Fi settings with network scan, router SSID, and password controls](docs/screenshots/live-webgui/wifi-settings.png)

![ESP32 firmware OTA panel with its image selector and upload control](docs/screenshots/live-webgui/ota-upload.png)

Board info values are live device data and differ by target and firmware version.

**NanoVNA-H4 controls and measurements**

![Main DipStick control view with band selection and the available measurement and NanoVNA-H4 panels](docs/screenshots/webgui-dipstick-controls.png)

![Band profile, ITU region, operating mode, sweep range, and multi-scan controls](docs/screenshots/live-webgui/band-region-mode.png)

![Antenna Check panel with SWR, Smith S11, and resistance and reactance charts](docs/screenshots/live-webgui/antenna-check-charts.png)

![Measurement charts area before a scan is run](docs/screenshots/webgui-measurement-charts.png)

![Tune panel with its target frequency control](docs/screenshots/live-webgui/tune.png)

![Calibration wizard with range selection and calibration-step controls](docs/screenshots/live-webgui/calibration-wizard.png)

![Cable Check panel for measuring cable loss](docs/screenshots/live-webgui/cable-check.png)

![Coax Test controls for open-end and short-end measurements](docs/screenshots/live-webgui/coax-test.png)

![Saved Results table when no NanoVNA-H4 results have been saved](docs/screenshots/live-webgui/saved-results.png)

![DipStick chart selector, frequency range, point count, and empty chart area](docs/screenshots/webgui-dipstick-charts.png)

![Advanced NanoVNA-H4 tools advertised by the connected NanoVNA-H4 firmware](docs/screenshots/webgui-advanced-h4-tools.png)

![DipStick configuration panel showing the temporary response that another NanoVNA operation is in progress](docs/screenshots/webgui-dipstick-configuration.png)

The DipStick configuration capture shows a transient busy response rather than loaded settings; it is not the normal configuration view. Actions such as scanning, calibration, saving results, or changing settings are not performed just to capture these screenshots.

## Offline RF wiki

Open the **Wiki** link in the WebGUI or browse directly to `/wiki/` on the device (for example, `http://192.168.4.1/wiki/` on the setup access point or `http://dipstick.local/wiki/` on a network that supports mDNS). This separate wiki is embedded in the firmware, so its articles and SVG illustrations remain available without internet access. It includes guides to NanoVNA DipStick and Companion, RF fundamentals, antennas, NanoVNA-H4 measurements, cables, troubleshooting, safety, and regulations. Navigation and search run locally in the browser, and the wiki follows the theme selected in the WebGUI. Its modular HTML, CSS, JS, and media sources are under [`docs/wiki/`](docs/wiki/).

## Acknowledgments

Thanks to [HamRadioDude](https://github.com/HamRadioDude) for the NanoVNA-DipStick project and support for this companion firmware, and to [thyamarkos](https://github.com/thyamarkos) for their work and support on NanoVNA-DipStick, including the [open pull requests](https://github.com/HamRadioDude/NanoVNA-DipStick/pulls?q=is%3Apr+state%3Aopen+author%3Athyamarkos).

## Author and license

Copyright (C) 2026 [Robert Rupa](https://github.com/RobertRupa).

This project is licensed under the GNU General Public License v3.0. See [LICENSE](LICENSE) for the full license text.
