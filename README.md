# NanoVNA DipStick ESP32 Companion — Wi-Fi for NanoVNA-H4

Open-source ESP32 Wi-Fi coprocessor firmware for the NanoVNA-H4 vector network analyzer (VNA), with an authenticated WebGUI, REST API, UART bridge, OTA updates and offline RF tools. Supports Seeed XIAO ESP32-C3, ESP32-C5, ESP32-C6 and ESP32-S3.

**[Project website](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/project.html) · [USB firmware WebFlasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/) · [Download firmware releases](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/releases) · [Documentation](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki)**

## Current capabilities

The Companion runs on XIAO ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 boards. It adds Wi-Fi, an authenticated WebGUI and REST API, OTA updates, offline RF and electronics knowledge bases, and a UART bridge to the NanoVNA-H4; the NanoVNA-H4 performs the RF measurements, and available tools depend on its firmware capabilities. With compatible NanoVNA-H4 DTAPI/1 firmware and SD assets, the WebGUI can browse, download, and upload files on the analyzer's SD card; deletion also requires a peer that supports the DTAPI DELETE extension. STM32 firmware can be uploaded through the authenticated WebGUI when the board's bootloader controls are available.

**No special NanoVNA firmware is required for hardware-level functionality such as the STM32 Flasher.** The Companion uses the STM32F303's native system-memory (ROM) bootloader over USART, entering bootloader mode through the BOOT0 and NRST signals. It is designed to work with the original/stock NanoVNA-H4 firmware as well as compatible custom firmware, provided the ESP32 is correctly powered and wired and the STM32 bootloader is accessible. No DTAPI support or modified NanoVNA application firmware is required for this operation. DTAPI-dependent features, such as SD-card file management, still require compatible NanoVNA firmware. See the [STM32 reset, boot and firmware update documentation](docs/github-wiki/H4-Connection-and-Wiring.md#nanovna-h4-stm32-reset-boot-and-esp32-module-control).

Before login, the WebGUI offers the public **Wiki**, **Electrical KB**, and **HAM KB** SD applications when installed. Wiki includes source-cited model/revision cards with explicit experimental status, local original diagrams, and detailed DipStick/Companion instructions; its text and images work offline, while opening citations requires a network. It also includes one generic NanoVNA family photo under CC BY-SA 4.0; the source does not identify its exact model or revision, and its credit and license are shown beside the image. HAM KB is an English offline amateur-radio reference with local topic search, original illustrations, and `global`, Europe (`eu`), and Poland (`pl`) regional packs; verify its dated regulatory guidance with the cited authority. Electrical KB is an offline electronics reference with local resistor color/SMD decoders, circuit examples, and diagrams. The application catalog and Wiki/Electrical KB/HAM KB/DipDesk shortcuts are in a collapsible right-hand sidebar. After login, **DipDesk** launches the protected SD app when installed; it is not embedded in firmware. DipDesk is inspired by the [original DipDesk project](https://github.com/myqrplife/DipDesk) and uses the authenticated NanoVNA-H4 API for scans, charts, tuning, cable/filter/choke checks, saved results, calibration, and S1P/CSV/Touchstone exports.

Install or update the ESP32 firmware with the [web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/). The USB installer lists published firmware releases, defaults to the latest stable release, and lets you choose an older release (also via `?release=v0.4.0`). Release-specific factory images are matched to the detected ESP32 chip and served directly by GitHub Pages to avoid cross-origin download failures. The page shows its own build commit and timestamp. The standalone ZIP selects its bundled images. If the catalog is unavailable, USB installation is disabled rather than installing an unknown version. Compatibility, setup, wiring, security, build, and API documentation is in the [project GitHub Wiki](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki), including the [full project documentation](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/wiki/Project-Documentation). The firmware source is in the [project repository](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion).

## Global LCD design system and SD theme resources

The progress loader becomes a full-screen overlay only while an uncached asset is being fetched from the NanoVNA-H4 SD card; browser-cache hits do not block the WebGUI.

The NanoVNA-DipStick LCD design system is the shared visual foundation for the firmware-hosted WebGUI: navigation, measurements, settings, forms, tables, dialogs, status and loading states all use the selected theme. The Companion does not show a second LCD screen, Canvas renderer, or pixel-matched menu. Its responsive views and actions remain ordinary accessible WebGUI content.

Use the **Font size** selector in the page header to choose 16–32 px (18 px by default); it is available before login and remembers the selection in browser storage for that WebGUI origin. The setting scales the WebGUI text and bitmap labels, but does not change content inside SD-app iframes or the browser's own zoom.

After login, a visible loader reads `sdcard/companion/theme/dipstick/index.json`, `sdcard/companion/fonts/fonts.json`, the selected theme profile, and the selected bitmap-font set. Reads use the existing authenticated `GET /api/v1/sd/file?path=...` route and are sequential because DTAPI file operations share the analyzer UART. SD requests wait up to 180 seconds for an in-progress NanoVNA-H4 operation to release that lock before returning busy. No firmware endpoint or DTAPI protocol extension is added.

Each of the five theme directories provides `theme.css`, `theme.json`, `design-tokens.json`, `layout.json`, `screens.json`, and `controls.json`. The v2 design-token, layout, and control contracts define global colors, spacing, typography roles, responsive layout, view labels, and component variants. `theme.css` declares global `:root` color tokens rather than an LCD-only selector. The `screens.json` files supply role labels for the local Measurements, NanoVNA-H4, SD files, and Settings navigation; routing and API actions remain in the firmware's local modules.

Font variants under `sdcard/companion/fonts/` pair PNG atlases with JSON metrics. The renderer keeps `lineHeight` in logical CSS pixels and scales physical glyph bounds and offsets independently from the advance used for text spacing, so bitmap overhangs are not clipped. A shared DOM typography component uses the larger SD atlas for short labels and body glyphs for compact buttons, while preserving readable semantic text for accessibility, longer content, and native form controls; the vertical sidebar toggle retains browser text to preserve its layout. It does not install PNG assets with `@font-face` or render a screen Canvas. Compatible original LCD `.FNT` files remain available under `sdcard/dipstick/fonts/`, but the WebGUI does not download them as part of its theme loader.

`main/webgui.html` is the shell template. The ordered CSS, component, core, and view sources under `main/webgui/` are bundled by `tools/build_webgui.py`; `main/CMakeLists.txt` runs this bundle and validates/synchronizes H4 theme data before embedding one complete HTML page. The browser requests no extra UI files from firmware. After the first successful SD read, theme and typography assets are persisted in origin-scoped browser `IndexedDB` and reused after page refreshes; parsed data and decoded atlases are also cached for the current page. Logout clears the in-memory session but retains these non-sensitive assets. **Reload SD assets** beside the theme selector clears the browser copy and fetches resources again; the button is hidden after a successful load and remains available while loading or when recovery is needed. If browser storage is unavailable or an entry is invalid, the WebGUI falls back to the existing SD read and validation path. Missing, invalid, oversized, or unsupported SD resources leave the embedded fallback theme and readable text active and offer a retry. See [`sdcard/companion/README.md`](sdcard/companion/README.md), [WebGUI and REST API](docs/github-wiki/WebGUI-and-REST-API.md), and [NanoVNA-H4 connection and serial](docs/github-wiki/H4-Connection-and-Wiring.md#sd-card-file-access) for the formats, requirements, fallback behavior, and existing SD/DTAPI transfer path.

## SD card applications

HAM KB’s English offline articles cover antenna construction and wavelength, feed-line loss/length, and resistive-SWR calculators; AM/FM receiver/transmitter concepts; communication protocols and decoding; a local Morse encoder/audio tool; and repeater architecture and operation. Its tools do not call the device API or access radio hardware; regulatory guidance is educational, date-qualified, and not authorization to transmit. Article text and media are available locally, while cited external sources require a network to open.

The canonical sources are maintained independently from the Companion package snapshots:

| Application | Source repository |
| --- | --- |
| Wiki | [NanoVNA-DipStick-Wiki](https://github.com/RobertRupa/NanoVNA-DipStick-Wiki) |
| Electrical KB | [NanoVNA-DipStick-Electrical-KB](https://github.com/RobertRupa/NanoVNA-DipStick-Electrical-KB) |
| HAM KB | [NanoVNA-DipStick-HAM-KB](https://github.com/RobertRupa/NanoVNA-DipStick-HAM-KB) |
| DipDesk SD app | [NanoVNA-DipStick-SD-DipDesk](https://github.com/RobertRupa/NanoVNA-DipStick-SD-DipDesk) |

Run `python -B tools/refresh_sd_apps.py` from the Companion repository to refresh the applications listed in `sdcard/companion/apps/manifest.json`. The catalog contains each app ID and its `gitUrl`; the script clones those sources, validates them, and stages every listed package before replacing any. This requires Git and network access, and a download or validation failure preserves the previous packages. The command recreates a listed package if its local directory is missing and leaves apps omitted from the catalog untouched. To install them, copy both `sdcard/companion/apps/manifest.json` and the generated app folders to matching paths under `companion/apps/` on the NanoVNA-H4 SD card. The WebGUI shows only listed apps with valid local package manifests; the device reads app files from the SD card and does not download them at runtime. `python -B tools/package_sd_apps.py` remains available for rebuilding from the checked-in source snapshots without fetching remote repositories. Only Wiki has a firmware fallback at `/wiki/`, built separately from the shorter `docs/wiki-fallback/` sources. See [`sdcard/companion/apps/README.md`](sdcard/companion/apps/README.md) for the catalog format and installation instructions.

## Docker build and test environment

The root `Dockerfile` provides the ESP-IDF 6.1.1 toolchain, matching the version used by CI. Build the image once, then mount the checkout into it to run tests or compile firmware:

```sh
docker build -t nanovna-companion-builder:esp-idf-6.1.1 .
docker run --rm -v "$PWD:/project" -w /project nanovna-companion-builder:esp-idf-6.1.1 \
  python -B -m unittest discover -s tools -p 'test_*.py'
```

Build one target in an isolated directory (replace `esp32c6` with `esp32c3`, `esp32c5`, or `esp32s3` as needed):

```sh
docker run --rm -v "$PWD:/project" -w /project -e IDF_GIT_SAFE_DIR=/project \
  nanovna-companion-builder:esp-idf-6.1.1 bash -c '
    set -e
    TARGET=esp32c6
    BUILD_DIR="build-docker-${TARGET}"
    idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" set-target "$TARGET"
    idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" build
  '
```

For all four validated factory images, the web flasher ZIP, and the SD-card assets ZIP, run the release script in the container:

```sh
docker run --rm -v "$PWD:/project" -w /project -e IDF_GIT_SAFE_DIR=/project \
  nanovna-companion-builder:esp-idf-6.1.1 \
  bash tools/firmware_release.sh release-assets/<release-id>
```

This creates local release assets only; it does not publish a GitHub release. The versioned `nanovna-dipstick-sdcard-<release-id>.zip` contains the files from `sdcard/` under their paths relative to that directory, ready to extract into the NanoVNA-H4 SD-card root. Detailed commands and build constraints are in [Build and release](docs/github-wiki/Build-and-Release.md#docker-build-and-test-environment).

## NanoVNA-H4 UART baud rate

The ESP32-to-NanoVNA-H4 UART defaults to `921600` baud when no baud rate has been saved. The authenticated WebGUI offers 24 supported rates: `300`, `600`, `1200`, `2400`, `4800`, `9600`, `14400`, `19200`, `28800`, `38400`, `57600`, `76800`, `115200`, `230400`, `460800`, `500000`, `576000`, `921600`, `1000000`, `1152000`, `1500000`, `2000000`, `2500000`, and `3000000` baud. A rate changed in the WebGUI is saved to ESP32 NVS and restored across restarts. Direct REST API changes are temporary by default; `POST /api/v1/uart/baud` saves a selected rate across restarts when passed `{"persist":true}`. Configure the NanoVNA-H4 to use the same rate; changing the ESP32 setting does not change the analyzer's setting.

## NanoVNA-H4 SD card files

The authenticated WebGUI's **NanoVNA-H4 SD card files** panel lists directories and files on the analyzer's SD card, downloads files, uploads files up to 8 MiB, and deletes files after confirmation. A blocking, accessible busy screen appears while the panel reads directories or transfers files, and pauses for overwrite or delete confirmation. Open the panel in the WebGUI to browse folders, select a file to download or delete, or choose a local file to upload into the current folder. Uploading an existing path requires explicit overwrite confirmation. Transfers use the analyzer's `DTAPI/1` framed file service and do not access an SD card attached to the ESP32; the interface does not format the card or delete directories. SD operations wait up to 180 seconds for another NanoVNA-H4 operation using the shared UART lock; a still-busy lock returns a service-unavailable error.

This feature requires a supported SD card in the NanoVNA-H4 and analyzer firmware built with the `dtapi file` service and SD assets support (the documented build enables `DTAPI=1 SD_ASSETS=1`). Deletion additionally requires the DTAPI DELETE extension; older STM32 peers can still list, download, and upload. The developer updater's automatic directory creation additionally requires the DTAPI MKDIR extension (`0x09`). See [NanoVNA-H4 connection and serial](docs/github-wiki/H4-Connection-and-Wiring.md#sd-card-file-access) for firmware/build prerequisites and [WebGUI and REST API](docs/github-wiki/WebGUI-and-REST-API.md#sd-card-file-examples) for authenticated API examples and limits.

To update files from the repository's `sdcard/` tree over the authenticated API, run `python tools/update_sdcard.py --base-url http://192.168.4.1` from the repository root. The developer script defaults to the WebGUI development credentials `dipstick` / `dipstick`; set `DIPSTICK_PASSWORD` in the environment to use a different password. It checks destination directories, creates and rechecks missing directories from parent to child, then uploads files sequentially and overwrites matching remote paths; transient SD/H4 busy `503` responses are retried up to twice. Automatic directory creation requires an H4 DTAPI peer with `MKDIR` (`0x09`) support; older peer firmware cannot perform this operation. `--dry-run` validates and lists the upload plan without contacting the device. The updater does not delete remote-only files. Each file is limited to 8 MiB and each relative SD path to 126 UTF-8 bytes.

To test the WebGUI file service without the NanoVNA-H4 SD card or STM32 firmware, run the optional Python DTAPI peer from the project root. Install its serial dependency and pass the UART port and baud rate used by the ESP32 (the baud rate defaults to `921600`):

```sh
python -m pip install -r tools/dtapi_server/requirements.txt
python -m tools.dtapi_server --port /dev/ttyUSB0 --baud-rate 921600
```

The peer serves the repository's `sdcard/` directory by default; use `--root /path/to/sdcard` to select another existing directory. It supports listing, downloads, uploads with overwrite, file deletion, and idempotent directory creation; it rejects traversal and resolved paths outside the root, and cannot delete directories. The ESP32 REST API remains authenticated. A NanoVNA-H4 STM32 peer must implement the DTAPI DELETE extension (`0x08`) for deletion and MKDIR (`0x09`) for automatic directory creation; older peers retain list, download, and upload compatibility.

To open the embedded WebGUI locally against an in-process DTAPI peer, run the loopback test adapter (no ESP32 or serial port is required):

```sh
python -m tools.dtapi_server.webgui_test --port 8765
```

Open `http://127.0.0.1:8765/` and use the adapter's test login `dipstick` / `dipstick`. The adapter assembles `main/webgui.html` and the ordered modules under `main/webgui/`, exposes the WebGUI login/status and SD REST routes, and carries SD requests over a pseudo-terminal to the Python DTAPI peer. It binds only to loopback and is not the ESP32 REST implementation; measurements and unrelated device controls are not simulated. By default it points to the repository's `sdcard/` directory, so use a separate temporary root for upload, overwrite, and delete testing rather than modifying project assets:

```sh
TEST_ROOT="$(mktemp -d)"
printf 'DTAPI test fixture\n' > "$TEST_ROOT/example.txt"
python -m tools.dtapi_server.webgui_test --port 8765 --root "$TEST_ROOT"
```

The authenticated WebGUI can now list and download the fixture, and safely exercise upload, overwrite, and confirmed file deletion within that temporary root. The automated REST-to-DTAPI integration checks use temporary roots as well: `python -m unittest tools.test_dtapi_server tools.test_dtapi_webgui`. See the [local DTAPI testing skill](.junie/skills/dtapi-local-test/SKILL.md) for the full repeatable workflow and limitations.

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
- Bluetooth Serial and native Bluetooth companion-app support.
- A small language model on newer ESP32 hardware, focused on NanoVNA-H4, radio, and ESP32 topics.

## WebGUI screenshots

These retained captures show the previous WebGUI styling and are references for existing controls, not screenshots of the new global theme. Some values are examples and vary with the connected board and NanoVNA-H4; the Board info capture shows an ESP32-C5. Analysis charts are empty until a scan or measurement is run. A new authenticated device capture was not available during this change.

**Login and device settings**

![WebGUI login page with the username field and password field](docs/screenshots/live-webgui/login.png)

![Settings overview with Board info, Wi-Fi, ESP32 firmware OTA, and Serial panels](docs/screenshots/live-webgui/settings-overview.png)

![Board info panel showing example ESP32-C5 hardware, firmware, memory, and partition information](docs/screenshots/live-webgui/board-info.png)

![Wi-Fi settings with network scan, router SSID, and password controls](docs/screenshots/live-webgui/wifi-settings.png)

![ESP32 firmware OTA panel with its image selector and upload control](docs/screenshots/live-webgui/ota-upload.png)

Board info values are live device data and differ by target and firmware version.

**NanoVNA-H4 controls and measurements**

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

Open **Wiki** from the WebGUI's public SD application when installed, or browse to `/wiki/` for the compact embedded firmware fallback (for example, `http://192.168.4.1/wiki/` on the setup access point or `http://dipstick.local/wiki/` on a network that supports mDNS). The full SD edition includes individually sourced model/revision cards with explicit experimental status, original local diagrams, and guides for DipStick installation/recovery/calibration/SD plus Companion setup, wiring, OTA, security, and troubleshooting. Both editions also package a generic NanoVNA family photograph under CC BY-SA 4.0; its source does not identify the hardware variant, and the local captions and `assets/media/attributions.json` records preserve attribution and license details. Both editions provide offline topic navigation and search with the same section IDs; external citations require a network to open. The SD package is generated from [`docs/wiki/`](docs/wiki/) and `/wiki/` from the concise `docs/wiki-fallback/` sources.

**HAM KB** is a separate public SD app for broader amateur-radio study; it does not replace Wiki or have a firmware `/wiki` fallback. Its local selector switches among the packaged global, EU/CEPT, and Poland catalogs. Regional regulation summaries include jurisdiction, official sources, and a review date; check those authorities for current legal requirements before operating. Build and install it with `python -B tools/package_sd_apps.py --ham-kb-only` as described in [`sdcard/companion/apps/README.md`](sdcard/companion/apps/README.md).

## Acknowledgments

Thanks to [HamRadioDude](https://github.com/HamRadioDude) for the NanoVNA-DipStick project and support for this companion firmware, and to [thyamarkos](https://github.com/thyamarkos) for their work and support on NanoVNA-DipStick, including the [open pull requests](https://github.com/HamRadioDude/NanoVNA-DipStick/pulls?q=is%3Apr+state%3Aopen+author%3Athyamarkos).

## Author and license

Copyright (C) 2026 [Robert Rupa](https://github.com/RobertRupa).

This project is licensed under the GNU General Public License v3.0. See [LICENSE](LICENSE) for the full license text.
