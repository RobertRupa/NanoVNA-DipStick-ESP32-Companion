# NanoVNA DipStick Companion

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

The Companion runs on XIAO ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 boards and connects a
NanoVNA-H4 to a browser-based control and analysis interface.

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
  comparison; and advanced H4 tools.
- Supports STM32F303 boot-mode, reset, and firmware-management operations when
  its control GPIOs are configured. The H4 firmware also provides a persistent
  **Enable ESP32 module** setting.
- Includes an offline RF wiki at `/wiki/`, with topic navigation, local search,
  illustrations, and a theme inherited from the WebGUI. Its content is embedded
  in the firmware and does not require an internet connection.
- Provides **Settings → Board info** with chip, firmware, uptime, reset, heap,
  PSRAM, UART, and partition details. Resource bars show CPU clock relative to
  the chip maximum, heap usage, and each partition's share of flash capacity;
  they do not represent instantaneous CPU load or firmware bytes used.
- Sends Wi-Fi, serial-activity, Bluetooth, and WebGUI-IP status to the H4 as a
  `dtapi status` command when reported values change. The Companion implements
  the sender only; H4 firmware needs a matching receiver to display it. See
  [the status protocol specification](docs/esp32-h4-status.md).

**NanoVNA-H4 firmware prerequisite:** H4 operation requires a NanoVNA-H4
firmware build containing the changes in
[HamRadioDude/NanoVNA-DipStick PR #443](https://github.com/HamRadioDude/NanoVNA-DipStick/pull/443),
in addition to the ESP32 Companion firmware. The Companion ESP32 image does not
replace or update the H4 firmware.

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

These screenshots show the current scan controls, measurement-analysis panels,
and TCP Serial settings. Analysis values depend on the connected H4, calibration,
and measurement setup.

![Antenna Check display showing live measurements and interactive tuning controls, demonstrating bidirectional communication with the NanoVNA-H4](docs/screenshots/bidirectional-communication.png)

![Band profile, region, mode, sweep-point, and single- and multi-band scan controls](docs/screenshots/band-scan-controls.png)

![Antenna Check analysis panels for SWR, Smith S11, and resistance and reactance](docs/screenshots/antenna-analysis-charts.png)

![TCP Serial console settings with the WebGUI session token masked](docs/screenshots/serial-console-settings.png)

The Serial screenshot shows TCP disabled and token authentication required; the
session token is masked. Check your own current settings before making changes,
and use **Save serial settings** to apply them in the WebGUI.

## Offline RF wiki

Open the **Wiki** link in the WebGUI or browse directly to `/wiki/` on the
device (for example, `http://192.168.4.1/wiki/` on the setup access point or
`http://dipstick.local/wiki/` on a network that supports mDNS). The wiki is
part of the firmware, so its articles and SVG illustrations remain available
without internet access. It includes guides to NanoVNA DipStick and Companion,
RF fundamentals, antennas, NanoVNA-H4 measurements, cables, troubleshooting,
safety, and regulations. Navigation and search run locally in the browser, and
the wiki follows the theme selected in the WebGUI. The modular HTML, CSS, JS,
and media sources are under [`docs/wiki/`](docs/wiki/).

## Release builds

Pushing a `v*` tag starts the GitHub Actions release workflow. It builds ESP-IDF
6.1.1 factory images for XIAO ESP32-C3, C5, C6, and S3, attaches all four
`dipstick-xiao-*-factory.bin` files to the GitHub release, and deploys the
web flasher to [GitHub Pages](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/).
The images are merged with the project's bootloader, partition table, and
application; the installer selects the matching chip automatically.
Using `workflow_dispatch` builds and validates the same four factory images,
packages a trial web flasher, and uploads a downloadable Actions artifact; it
does not create a release or deploy GitHub Pages.
The self-hosted Actions runner must be version 2.327.1 or newer for the
Node.js 24-based actions used by this workflow.

For a local release bundle, activate ESP-IDF 6.1.1 to match the workflow and run
`bash tools/firmware_release.sh`. The script builds each target with an
isolated build directory and `sdkconfig`, then writes the four factory images
and a versioned web flasher ZIP to `release-assets/<tag-or-branch>/`. An optional
output directory can be passed as the script's first argument.

The ESP-IDF 6.1.1 application builds for ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3. A
separate NanoVNA-H4 firmware build enables its USART1 shell as the UART
coprocessor link; it must include the changes in
[PR #443](https://github.com/HamRadioDude/NanoVNA-DipStick/pull/443).

## Configure and build

Use ESP-IDF 6.1.1 and a module with at least 4 MB flash. The C5 and S3 targets
select the 8 MB flash profile; C3 and C6 use the 4 MB profile. From this directory,
select one target, configure credentials and pins, then build:

```sh
idf.py set-target esp32c3
idf.py menuconfig
idf.py build
```

The build downloads the latest H4 LCD theme palette from the original
[NanoVNA-DipStick repository](https://github.com/HamRadioDude/NanoVNA-DipStick)
and uses it for the WebGUI theme selector and colors. If upstream cannot be
reached, it uses the checked-in snapshot in `tools/h4_themes_fallback.json` so
the build can continue offline; malformed upstream data still stops the build.
The snapshot may lag behind upstream until it is refreshed. H4 screens are
drawn by firmware code rather than separate per-theme image assets.

Repeat with `esp32c5`, `esp32c6`, or `esp32s3` to build those variants. These are
the ESP-IDF chip targets used by the four XIAO board variants. Fresh
configurations combine `sdkconfig.defaults` with any `sdkconfig.defaults.<target>`
profile and the target-specific pin defaults in
`main/Kconfig.projbuild`. The default WebGUI username and password are both
`dipstick`; the WebGUI offers an optional prompt to change the default login
after the first login. The Wi-Fi setup access point password also defaults to
`dipstick` and is a separate setting. An old configuration with an empty AP
password also falls back to `dipstick`. Change the AP password separately in
**NanoVNA DipStick Companion** if you want to secure the AP with a non-default
key. The XIAO defaults are:

| Board / IDF target | UART RX (H4 TX) | UART TX (H4 RX) | STM32 BOOT0 | STM32 NRST GPIO |
| --- | --- | --- | --- | --- |
| XIAO ESP32-C3 / `esp32c3` | D2 / GPIO4 | D3 / GPIO5 | D1 / GPIO3 | D10 / GPIO10 |
| XIAO ESP32-C5 / `esp32c5` | D9 / GPIO9 | D10 / GPIO10 | D4 / GPIO23 | D5 / GPIO24 |
| XIAO ESP32-C6 / `esp32c6` | D9 / GPIO20 | D10 / GPIO18 | D4 / GPIO22 | D5 / GPIO23 |
| XIAO ESP32-S3 / `esp32s3` | D9 / GPIO8 | D10 / GPIO9 | D4 / GPIO5 | D5 / GPIO6 |

The S3 uses the same XIAO pad labels as the C5; its chip GPIO numbers differ.
The S3 pin mapping follows [Seeed's XIAO ESP32-S3 pin map](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/).

The UART pins leave the boards' D6/D7 UART0 pins free. On the C3, D2/D3 also
have JTAG alternate functions; using them for UART means those pins are not
available for external JTAG. Other ESP32 boards use generic defaults and have
STM32 control disabled; set their GPIOs in menuconfig only after checking the
board pinout and whether the direct wiring described below is appropriate.
During ESP32 initialization, the configured control GPIOs are set for normal
operation: BOOT0 is low and NRST is released. The firmware changes these lines
when an STM32 reset or boot-mode action is requested.

The C3/C6 partition table reserves two 1.875 MiB OTA slots for 4 MB flash
modules. C5/S3 use a separate 8 MB profile with two 3.875 MiB OTA slots. The
generated firmware is `build/nanovna_dipstick_companion.bin`.

## Add a new ESP32 board target

Use this checklist when bringing up another ESP32 board. The ESP-IDF target is
the chip family (for example, `esp32c6`), not necessarily the board's product
name. Confirm the exact chip and board revision, and make sure the ESP-IDF
version used by local builds and CI supports that target.

1. **Verify the hardware.** Record the board's flash capacity, PSRAM presence,
   PSRAM bus mode and speed, USB/serial behavior, and the manufacturer pinout.
   Identify GPIOs for H4 UART TX/RX and optional STM32 BOOT0/NRST control; check
   voltage levels, boot-strapping pins, and conflicts with USB or other board
   functions. Do not infer GPIO numbers from another board that uses the same
   XIAO pad labels.
2. **Configure the target.** The shared `sdkconfig.defaults` is used by every
   target. Add `sdkconfig.defaults.<target>` only for settings that differ,
   such as flash size, partition-table filename, or supported PSRAM mode and
   speed. Select or add a partition CSV that matches the actual flash layout
   and leaves valid OTA slots; do not assume the existing 4 MiB and 8 MiB
   layouts fit a different capacity. In `main/Kconfig.projbuild`, add
   target-specific UART and optional STM32-control GPIO defaults only after
   verifying the board pinout. Keep generic control defaults disabled for
   unverified boards, and adjust GPIO ranges if the chip requires it.
3. **Check firmware compatibility.** Review target-specific code and
   dependencies for supported peripherals, memory/PSRAM assumptions, USB
   console behavior, and GPIO capabilities. Update capability reporting or
   feature guards if a feature is unavailable on the new chip.
4. **Build in an isolated directory.** Activate the intended ESP-IDF version,
   clear an inherited `IDF_TARGET`, and use a separate build directory and
   `sdkconfig` for the target:

   ```sh
   TARGET=esp32xx
   BUILD_DIR="build-verify-${TARGET}"
   unset IDF_TARGET
   idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" set-target "$TARGET"
   idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" build
   ```

   Verify the generated `sdkconfig` and `CMakeCache.txt` identify the requested
   target, flash size, and partition profile. Parse the generated partition
   table and confirm both OTA slots and the application image fit. The build
   also synchronizes the H4 theme, using the checked-in fallback snapshot if
   upstream is unreachable. Test serial, WebGUI/API, and boot behavior on the
   actual board before marking its wiring or features as supported; do not
   flash it unless installation was explicitly requested.
5. **Integrate and document it.** Update the board specifications and pin map
   in this README, plus any relevant wiring or flashing instructions. Add the
   target to both the build matrix and the explicit factory-image package list
   in `.github/workflows/release.yml`; update `webflasher/manifest.json` and
   the board descriptions/wiring in `webflasher/index.html`. Review
   `tools/esp32/` helpers and extend their target checks only if their reset or
   flashing procedure is valid for this board. Keep the supported-target list
   and profile summary in `.junie/skills/esp-idf-build/SKILL.md` in sync.

## Flash the ESP32 firmware

Use the firmware built for the exact chip variant on your board: `esp32c3`,
`esp32c5`, `esp32c6`, or `esp32s3`. The `.bin` file is the ESP32 coprocessor firmware;
it does not update the NanoVNA-H4 firmware.

### First install or recovery over USB

With ESP-IDF 6.1.1 activated, from this directory configure and build for the
board's target (replace `esp32c3` with `esp32c5`, `esp32c6`, or `esp32s3` as appropriate):

```sh
idf.py set-target esp32c3
idf.py menuconfig
idf.py build
```

In **NanoVNA DipStick Companion**, the access-point password and WebGUI login
default to `dipstick`; change the AP password there if desired. Set the UART
pins to match the board. Connect the board using a USB data cable and identify its
serial port (for example, `/dev/ttyACM0` or `/dev/ttyUSB0` on Linux,
`/dev/cu.usbmodem*` on macOS, or `COM3` on Windows). Then flash and open the
serial monitor. For XIAO ESP32-C3/C6/S3, use the standard command:

```sh
idf.py -p PORT flash monitor
```

Replace `PORT` with the actual port name. On XIAO ESP32-C5, the native USB
Serial/JTAG reset can leave the chip in ROM download mode after flashing because
it may only reset the core without re-sampling the BOOT strap. Use the helper
instead; it builds the configured `build-xiao-c5` image, flashes the bootloader,
partition table and application, then requests a full watchdog reset:

```sh
bash tools/esp32/flash_xiao_c5_usb.sh PORT
```

Run it from this repository's root with ESP-IDF 6.1.1 activated and replace `PORT` with the
actual port. Release the board's BOOT button and ensure GPIO9 is not held low
externally. If automatic download mode fails, follow the board vendor's
BOOT/RESET procedure. Do not select a build made for a different ESP32 variant.

To request ROM download mode over USB without writing flash, use the standalone
helper (replace the target and port as needed):

```sh
bash tools/esp32/enter_xiao_bootloader_usb.sh esp32c5 PORT
```

It asks `esptool` to perform the USB reset sequence, verifies the chip ID, and
leaves the chip in its ROM bootloader. It does not erase or write flash. This
works only while the board's USB auto-download interface is available; if the
application has disabled or repurposed USB, the ROM strap must still be set
with the board's BOOT/RESET controls. The boot strap is sampled by hardware at
reset, so an application-only restart command cannot reliably replace that
hardware path.

### Update over Wi-Fi (OTA)

OTA requires a running ESP32 application and access to its WPA2 access point.
Build or obtain `build/nanovna_dipstick_companion.bin` for the same chip variant as the
device. Join the configured AP, open `http://192.168.4.1/`, log in with the
WebGUI account, expand **ESP32 firmware OTA**, choose the `.bin` file, and confirm **Upload and
restart**. The device writes the image to the inactive OTA slot, validates it,
switches boot slots, and restarts; reconnect to the AP when it comes back.

The authenticated REST equivalent sends the raw application image (not a
bootloader or merged flash image) to `/api/v1/ota`:

```sh
curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/octet-stream' \
  --data-binary @build/nanovna_dipstick_companion.bin \
  http://192.168.4.1/api/v1/ota
```

Use the session `TOKEN` obtained from `/api/v1/auth/login`; do not commit or
share it. Each OTA slot is 1.875 MiB on C3/C6 and 3.875 MiB on C5/S3, so the
application image must fit the board's slot.
OTA is plain HTTP on the private AP, not TLS: do not expose the AP or API to an
untrusted network. If the app is not running, the wrong target was installed,
or OTA cannot connect, recover over USB using the steps above. A change to the
bootloader or partition table also requires USB flashing.

### NanoVNA-H4 (STM32) reset, boot and ESP32 module control

When the BOOT0 and NRST GPIOs are configured, the authenticated WebGUI and REST
API can restart the STM32F303 into its flash application or select system-memory
boot mode. Use **Restart STM32 (H4 application)** for a normal reboot. The H4
firmware has an **Enable ESP32 module** toggle under **Settings**, enabled by
default and saved across restarts. Disabling it holds the ESP32 EN line in reset;
enabling it releases reset and starts the coprocessor. This controls its reset
line, not its power supply.

The STM32 firmware update section uploads a raw STM32F303 `.bin` or DfuSe
`.dfu` image from the ESP32 to the H4 over USART. The WebGUI validates the
DfuSe structure and CRC, then preserves its segment addresses. The updater
requires configured BOOT0 and NRST controls; the ROM bootloader and flash size
are checked before erasing, bytes outside image segments and the final 8 KiB
are preserved, and every affected page is read back and verified. Keep both
boards powered throughout the update. If programming fails after erase begins,
the STM32 stays in its ROM bootloader so the image can be retried. `/api/v1/ota`
continues to update only the ESP32.

The confirmed H4 test target uses a 256 KiB flash map, configured by
`CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB=256`; the updater logs both this override
and the size reported by the STM32 ROM. This is an explicit hardware setting,
not an automatic conversion of the ROM value. For a different H4, verify its
flash capacity before using the override; set the option to `0` to use ROM
auto-detection or to `128` for a verified 128 KiB unit.

### TCP Serial console

The **Serial** settings panel can enable a TCP console shared with the STM32
UART. TCP is disabled by default; when enabled, the port is configurable from
1024 through 65535. Session-token authentication is enabled by default and can
be toggled in the same panel. With authentication enabled, connect to the
configured port and send `AUTH <session token>` as the first line, using the
current WebGUI session token shown in **Serial** settings. Then send supported
H4 console commands as newline-terminated ASCII lines and read their console
responses. Commands outside the console allowlist are rejected.

This interface lets compatible external applications or add-on hardware
control the H4 by acting as clients for its supported console command format.
It is not an unrestricted raw TCP-to-UART bridge. Only one TCP client is served
at a time; additional connections are closed while that client is active.
TCP is unencrypted, including the session-token handshake, so use it only on a
trusted network and do not expose the port to the public internet. Keep the
session token private.

### Tested wiring: NanoVNA-H4 and XIAO ESP32-C3/C5/C6

The defaults follow Seeed's official pin maps for the [XIAO ESP32-C3](https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/), [XIAO ESP32-C5](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/), and [XIAO ESP32-C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/). They avoid each board's boot-strapping pins and keep D6/D7 UART0 free. The C3 uses D1 and D10 for STM32 control; C5 and C6 use D4 and D5. The S3 defaults use the same pad labels as C5 (D9/D10 for UART and D4/D5 for STM32 controls), with the S3-specific GPIO mapping shown above; the S3 assembly has not been hardware-tested here.

Photos of the tested assembly, showing the XIAO connected to the NanoVNA-H4:

![Front view of the XIAO ESP32 connected to the NanoVNA-H4](webflasher/assets/nanovna-xiao-wiring-front.png)

![Back view of the XIAO ESP32 connected to the NanoVNA-H4](webflasher/assets/nanovna-xiao-wiring-back.png)

| Signal | NanoVNA-H4 / STM32F303 | XIAO ESP32-C3 | XIAO ESP32-C5 | XIAO ESP32-C6 | Connection |
| --- | --- | --- | --- | --- | --- |
| UART H4 → ESP32 | USART1 TX, PA9 | D2 / GPIO4 (RX) | D9 / GPIO9 (RX) | D9 / GPIO20 (RX) | Crossed 3.3 V UART |
| UART ESP32 → H4 | USART1 RX, PA10 | D3 / GPIO5 (TX) | D10 / GPIO10 (TX) | D10 / GPIO18 (TX) | Crossed 3.3 V UART |
| STM32 boot select | BOOT0 | D1 / GPIO3 | D4 / GPIO23 | D4 / GPIO22 | Direct connection; no added series resistor or pull-down |
| STM32 reset control | NRST | D10 / GPIO10 | D5 / GPIO24 | D5 / GPIO23 | Direct connection; firmware uses active-low open-drain GPIO |
| ESP32 start/reset | PA4 | XIAO EN | XIAO EN | XIAO EN | Direct connection |
| Common reference | GND | GND | GND | GND | Direct connection |

The table describes the direct signal wiring used by the tested assembly; no
external series resistors, added pull resistors, or transistor stages are
inserted between these pins. The firmware uses an active-low open-drain GPIO
for NRST and selects BOOT0 before pulsing NRST to enter the STM32 bootloader.
This pinout documents the tested H4/XIAO setup, not a generic interface for
other boards or revisions. It describes signal connections only; follow the
tested assembly's existing power arrangement. Never apply 5 V to a GPIO.

For browser-based installation and illustrated wiring instructions, see the
[web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/).

## ESP-IDF 6.1.1 build diagnostics

Clean builds for ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 succeed. The
remaining notices originate in ESP-IDF under `$IDF_PATH/components`: Kconfig
hex-literal deprecations and Bluedroid choice-symbol warnings; CMake also warns
about private include dependencies between `esp_wifi` and `wpa_supplicant`.

These are upstream diagnostics; the project does not patch ESP-IDF or suppress them globally.

## H4 UART connection

After startup, the ESP32 sends an initial status command and sends another when
a reported value changes. The command is a CR-terminated line; its exact field
semantics, example, signal thresholds, and receiver limitation are documented
in [the ESP32-to-H4 status protocol specification](docs/esp32-h4-status.md).

This repository implements only the ESP32 sender. The H4 firmware must also
implement the `dtapi status` receiver to accept and display this command; the
current H4 DTAPI command set does not include that receiver yet.

Build the companion H4 image from the root of the
[NanoVNA-DipStick repository](https://github.com/RobertRupa/NanoVNA-DipStick):

```sh
make TARGET=F303 ESP32=1
```

On the H4, open **Settings → Serial** and press **CHANGE** until the
value reads **Serial**. This switches the console to USART1 and saves the
selection; choose **USB** to return to the H4 USB console. The ESP32 defaults to
115200 baud; the WebGUI can select 9600, 19200, 38400, 57600, or 115200 baud
until the ESP32 restarts. Set both ends to the same rate. A fresh H4
configuration in this build selects Serial by default; an existing saved
configuration keeps its current USB/Serial selection.

Connect common ground and cross the 3.3 V UART lines:

| NanoVNA-H4 / STM32F303 | XIAO ESP32-C3 | XIAO ESP32-C5 | XIAO ESP32-C6 | XIAO ESP32-S3 |
| --- | --- | --- | --- | --- |
| USART1 TX, PA9 | D2 / GPIO4 (RX) | D9 / GPIO9 (RX) | D9 / GPIO20 (RX) | D9 / GPIO8 (RX) |
| USART1 RX, PA10 | D3 / GPIO5 (TX) | D10 / GPIO10 (TX) | D10 / GPIO18 (TX) | D10 / GPIO9 (TX) |
| GND | GND | GND | GND | GND |

PA9 and PA10 are the USART1 alternate-function pins in the H4 board definition;
check that the corresponding MCU pads are accessible on the specific unit.
Do not connect 5 V UART signals. For BOOT0, NRST and the H4-to-ESP32 EN
control wiring, see [the tested pinout above](#tested-wiring-nanovna-h4-and-xiao-esp32-c3c5c6).

ESP32 UART transactions are serialized through a dedicated worker and queue,
so HTTP/H4 request tasks do not read or write the STM32 UART directly. The
worker is pinned to core 1 on dual-core ESP32-C5; ESP32-C3 and ESP32-C6 have one
CPU core, so they use the same worker task on core 0 rather than a separate
physical CPU. Router connection attempts scan all channels and prefer the
strongest matching AP, retry transient disconnects up to three times, and
report authentication/security failures separately from DHCP timeouts.

## WebGUI and REST API

Join the configured Wi-Fi access point and open `http://192.168.4.1/`. The
default WebGUI login is `dipstick` / `dipstick`; after login the page can prompt
you to change it, or you can continue with the default. A changed login is
stored in NVS as a salted PBKDF2-HMAC-SHA-256 hash and survives restarts and OTA
updates. The AP password is a separate setting and is not changed by this
prompt. The page keeps its random session token in the tab's `sessionStorage`
and sends it only in an
`Authorization: Bearer` header. The
WebGUI provides band/region/mode selection, single and multi-band scans, Tune,
the calibration wizard, Cable Check, Coax Test, Saved Results, raw diagnostics,
ESP32 OTA, and STM32 boot/reset controls when configured.

After login, **Router Wi-Fi** can scan for nearby networks and fill the SSID
when you select one; hidden networks can still be entered manually. Scanning
temporarily enables the station interface while keeping the setup AP active,
and may briefly interrupt AP traffic. Enter the router password and choose
**Connect to router** to test the connection. The setup AP remains available
while the router connection is tested; only a successful DHCP connection with
mDNS started is saved. The browser receives
`http://dipstick.local/` and the DHCP address before the setup AP is disabled.
Connect the browser device to the same router and open that hostname; if the
client does not resolve `.local`, use the DHCP address displayed in the panel
or find it in the router's client list. On reboot, the ESP32 retries the saved
network. If no network is saved or the connection fails, the setup AP and
WebGUI return at `192.168.4.1`. **Forget network and return to setup AP** removes
the saved credentials and restarts the AP path. A failed connection attempt
does not replace the previous saved credentials.

While the setup SoftAP is active, its DNS responder resolves IPv4 (`A`) queries
to the AP address and redirects unknown HTTP paths and common connectivity-check
requests (including Android's `generate_204`) to the WebGUI login page. Android
or another client may show its captive-network sign-in window after joining;
this behavior depends on the client OS and settings. HTTPS is not intercepted,
and `/api/...` paths are not redirected; existing API endpoints retain their
normal authentication requirements. If automatic detection is unavailable,
open `http://192.168.4.1/` manually.

The Wi-Fi password is sent to the device over plain HTTP and NVS encryption is
not enabled by this project. Configure the device only from a trusted local
network; do not expose the WebGUI/API to the internet, and enable flash/NVS
encryption separately if protection against physical flash reads is required.

Every authenticated feature route below requires the session Bearer token. The public login
route exchanges the username/password for a random token; `/api/v1/status`
remains public and reports whether default WebGUI credentials are still
active, including the default username.

At startup the ESP32 queries the H4 over UART for its `DTAPI/1 CAPS` response
before starting the HTTP server. The authenticated capabilities endpoint uses
the latest successful response, and the WebGUI builds its selectors and feature
panels from the reported bands, modes, regions, and supported functions.

| Method and route | Purpose and body/query |
| --- | --- |
| `GET /api/v1/status` | Public ESP target/version and UART settings; reports default-credential state (and its username) and STM32-control availability. |
| `POST /api/v1/auth/login` | Public login: `{"username":"dipstick","password":"dipstick"}` returns a session Bearer token. |
| `POST /api/v1/auth/credentials` | Authenticated update: `{"username":"newname","password":"newpassword"}`; requires 1–32 allowed login characters and an 8–63 character printable-ASCII password. Returns a replacement session token. |
| `GET /api/v1/wifi/status` | Authenticated Wi-Fi state, saved SSID, DHCP IP and hostname; never returns a password. |
| `GET /api/v1/wifi/scan` | Authenticated scan of up to 20 visible networks, strongest duplicate SSID first; returns SSID, RSSI and security type only. Available while the setup AP is active; scan results are not saved. |
| `POST /api/v1/wifi/connect` | Authenticated router setup: `{"ssid":"Home Wi-Fi","password":"router-secret"}`. Saves credentials only after connection and mDNS succeed; returns the next URL and DHCP IP. An empty password is allowed for open networks. |
| `POST /api/v1/wifi/forget` | Authenticated removal: `{"confirm":true}` clears saved router credentials and returns to the setup AP after the response. |
| `POST /api/v1/uart/baud` | `{"baud":38400}` changes the ESP32 UART to one of 9600, 19200, 38400, 57600, or 115200 baud until restart. Configure the H4 to match. |
| `GET /api/v1/capabilities` | H4 band profiles and frequency limits, modes, ITU regions, current selection, calibration state, and supported feature flags. The WebGUI hides feature panels not reported by the H4. |
| `POST /api/v1/scan` | Single scan: `{"band_id":5,"region_id":2,"mode_id":0,"points":201}`. Optional `start_hz` and `stop_hz` must be supplied together and stay inside the selected band. |
| `POST /api/v1/scan` | Multi-scan: `{"band_ids":[0,1,2],"region_id":2,"mode_id":0,"points":51}`. Up to 10 band IDs; at most 51 points per band. |
| `POST /api/v1/tune` | `{"frequency_hz":14200000}` returns SWR and R/X at the requested frequency. |
| `GET /api/v1/calibration` | Current calibration range, step, completion and active state. |
| `POST /api/v1/calibration` | `{"action":"begin","range":0,"confirm":true}`; collect with `action` equal to `open`, `short`, or `load`, or cancel with `abort`. The WebGUI explicitly confirms every calibration action. Range IDs are 0–3. |
| `POST /api/v1/cable` | No body required. Returns Cable Check metrics and the frequency/loss table. |
| `POST /api/v1/coax` | `{"action":"open"}` followed by `{"action":"short"}` returns Coax Test readings and Z₀. |
| `GET /api/v1/results` | Lists saved results. `?seq=7` fetches one result and its SWR curve; `?compare=7&with=8` fetches two curves for comparison. |
| `POST /api/v1/results` | `{"action":"save","confirm":true}` saves the current valid analysis. The WebGUI asks before writing. |
| `DELETE /api/v1/results?seq=7&confirm=true` | Deletes the result with sequence 7. The WebGUI asks before deleting. |
| `POST /api/v1/command` | Advanced raw shell endpoint; accepts `{"command":"version"}` and returns the H4 text response. The command grammar is strictly allow-listed; quick read-only diagnostics have a 5-second transport timeout, while longer operations use the configured limit. |
| `POST /api/v1/stm32/bootloader` | `{"confirm":true}` selects STM32 system-memory boot mode by setting BOOT0 and pulsing NRST. Use the firmware endpoint below to transfer an image. |
| `POST /api/v1/stm32/reset` | `{"confirm":true}` resets the STM32 with BOOT0 low so the H4 flash application starts. |
| `POST /api/v1/stm32/firmware` | Raw application `.bin` body (`application/octet-stream`) or a sparse `H4FW` segment envelope (`X-STM32-Image-Format: sparse-v1`), plus `X-Confirm-STM32-Update: true`. Authenticated; requires the BOOT0/NRST GPIO controls and a supported STM32F303 ROM bootloader. |
| `POST /api/v1/ota` | Raw ESP32 `.bin` image body; validates and reboots into the new image. |

The server validates band IDs, region/mode IDs, frequencies, scan point
counts, action names, and result sequence IDs before building H4 commands.
Errors use JSON and appropriate HTTP status codes (including `400` for invalid
input, `409` when there is no current analysis to save, and `504` for UART
timeouts). Raw `scan` is limited to output mask 7; the restricted `dtapi`
command family exposes the same typed operations for diagnostics.
When feature discovery fails, expand **NanoVNA-H4 controls** and use **Test H4
serial link** to send the read-only `version` command independently of the
capabilities parser. A timeout means no valid shell response arrived; verify
the H4 is in `Serial` mode, uses 38400 baud, and has crossed TX/RX plus common
ground to the ESP32.

Log in to obtain a session token, then use it for protected API requests:

```sh
TOKEN=$(curl --fail-with-body --silent --show-error \
  -H 'Content-Type: application/json' \
  --data '{"username":"dipstick","password":"dipstick"}' \
  http://192.168.4.1/api/v1/auth/login | jq -r .token)

curl -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/json' \
  --data '{"band_id":5,"region_id":2,"mode_id":0,"points":201}' \
  http://192.168.4.1/api/v1/scan
```

Configure the router connection from the setup AP with the session token:

```sh
curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/json' \
  --data '{"ssid":"Home Wi-Fi","password":"router-secret"}' \
  http://192.168.4.1/api/v1/wifi/connect
```

The response includes the mDNS hostname and DHCP IP; switch the client to the
same router before browsing to `http://dipstick.local/`. To clear the saved
network and restore setup AP access:

```sh
curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/json' \
  --data '{"confirm":true}' \
  http://192.168.4.1/api/v1/wifi/forget
```

For a protected Saved Results deletion, include the confirmation query:

```sh
curl -X DELETE \
  -H "Authorization: Bearer ${TOKEN}" \
  'http://192.168.4.1/api/v1/results?seq=7&confirm=true'
```

To select STM32 system-memory boot mode, send the explicit confirmation body:

```sh
curl -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/json' \
  --data '{"confirm":true}' \
  http://192.168.4.1/api/v1/stm32/bootloader
```

Use the same request body with `/api/v1/stm32/reset` to return the H4 to its
flash application. Both requests reset the STM32 and interrupt measurements.

To upload an H4 application image, use the WebGUI confirmation or send the raw
`.bin` image with the additional explicit confirmation header:

```sh
curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/octet-stream' \
  -H 'X-Confirm-STM32-Update: true' \
  --data-binary @h4-firmware.bin \
  http://192.168.4.1/api/v1/stm32/firmware
```

The REST endpoint treats a raw `.bin` as one segment starting at `0x08000000`.
For sparse DfuSe transfers, the body starts with `H4FW`, version `1`, segment
count, two zero bytes, then little-endian 32-bit address/size pairs followed by
the segment bytes in table order. Only the WebGUI parses `.dfu` containers; it
checks the DfuSe CRC before sending this envelope.

Only STM32F303 devices with a 128 or 256 KiB flash size are accepted. The first
segment must start at `0x08000000` with valid reset vectors; all segments must
fit below the preserved final 8 KiB (120 KiB or 248 KiB maximum payload,
respectively). Do not use an ELF or ESP32 image. A failed transfer after
erasing starts leaves the chip in its ROM bootloader for a retry.

OTA uses HTTP on the private WPA2 access point rather than TLS. Do not expose
the AP or its control endpoints to an untrusted network.
