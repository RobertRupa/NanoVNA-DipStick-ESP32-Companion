# ESP32 Wi-Fi coprocessor

The ESP32 firmware source, release builds, and browser installer live in the
[NanoVNA-DipStick-ESP32-Companion repository](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion).
To install a release without a local toolchain, open the
[ESP32 web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/)
in Chrome or Edge and connect the XIAO board over USB.

## Release builds

Pushing a `v*` tag starts the GitHub Actions release workflow. It builds ESP-IDF
6.1.0 factory images for XIAO ESP32-C3, C5, and C6, attaches the three
`dipstick-xiao-esp32c*-factory.bin` files to the GitHub release, and deploys the
web flasher to [GitHub Pages](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/).
The images are merged with the project's bootloader, partition table, and
application; the installer selects the matching chip automatically.

The ESP-IDF 6.1.0 application builds for ESP32-C3, ESP32-C5, and ESP32-C6. It
runs a WPA2 setup/recovery access point and can connect as a saved router client
with mDNS, alongside a small WebGUI, authenticated REST controls, OTA, and
optional STM32F303 BOOT0/NRST control. A separate H4 firmware build enables
its USART1 shell as the UART coprocessor link and adds a persistent **Enable
ESP32 module** toggle under **Settings**.

## Configure and build

Use ESP-IDF 6.1.0 and a module with at least 4 MB flash. From this directory,
select one target, configure credentials and pins, then build:

```sh
idf.py set-target esp32c3
idf.py menuconfig
idf.py build
```

Repeat with `esp32c5` or `esp32c6` to build those variants. These are the ESP-IDF
chip targets used by the three XIAO board variants. Fresh configurations use
the defaults from `sdkconfig.defaults` and the target-specific pin defaults in
`main/Kconfig.projbuild`. The default Wi-Fi access-point
password and WebGUI login/password are `dipstick`; the WebGUI offers
an optional prompt to change the default login/password after the first login.
An old configuration with an empty AP password also falls back to `dipstick`.
Change the Wi-Fi password separately in **DipStick ESP32 coprocessor** if you
want to secure the AP with a non-default key. The XIAO defaults are:

| Board / IDF target | UART RX (H4 TX) | UART TX (H4 RX) | STM32 BOOT0 | STM32 NRST driver |
| --- | --- | --- | --- | --- |
| XIAO ESP32-C3 / `esp32c3` | D2 / GPIO4 | D3 / GPIO5 | D1 / GPIO3 | D10 / GPIO10 |
| XIAO ESP32-C5 / `esp32c5` | D9 / GPIO9 | D10 / GPIO10 | D4 / GPIO23 | D5 / GPIO24 |
| XIAO ESP32-C6 / `esp32c6` | D9 / GPIO20 | D10 / GPIO18 | D4 / GPIO22 | D5 / GPIO23 |

The UART pins leave the boards' D6/D7 UART0 pins free. On the C3, D2/D3 also
have JTAG alternate functions; using them for UART means those pins are not
available for external JTAG. Other ESP32 boards use generic defaults and have
STM32 control disabled; set their GPIOs in menuconfig only after checking the
board pinout and wiring suitable transistor drivers. Configured control GPIOs remain
high-impedance during ESP32 startup; they are initialized to their inactive
levels only when a reset or boot-mode action is explicitly requested, so the
default ESP32 firmware does not hold the STM32 in reset or alter its boot mode.

The fixed partition table reserves two 1.875 MB OTA slots and is intended for
4 MB flash modules. The generated firmware is `build/dipstick_esp32.bin`.

## Flash the ESP32 firmware

Use the firmware built for the exact chip variant on your board: `esp32c3`,
`esp32c5`, or `esp32c6`. The `.bin` file is the ESP32 coprocessor firmware;
it does not update the NanoVNA-H4 firmware.

### First install or recovery over USB

With ESP-IDF 6.1.0 activated, from this directory configure and build for the
board's target (replace `esp32c3` with `esp32c5` or `esp32c6` as appropriate):

```sh
idf.py set-target esp32c3
idf.py menuconfig
idf.py build
```

In **DipStick ESP32 coprocessor**, the access-point password and WebGUI login
default to `dipstick`; change the AP password there if desired. Set the UART
pins to match the board. Connect the board using a USB data cable and identify its
serial port (for example, `/dev/ttyACM0` or `/dev/ttyUSB0` on Linux,
`/dev/cu.usbmodem*` on macOS, or `COM3` on Windows). Then flash and open the
serial monitor. For XIAO ESP32-C3/C6, use the standard command:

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

Run it from this repository's root with ESP-IDF 6.1.0 activated and replace `PORT` with the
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
Build or obtain `build/dipstick_esp32.bin` for the same chip variant as the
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
  --data-binary @build/dipstick_esp32.bin \
  http://192.168.4.1/api/v1/ota
```

Use the session `TOKEN` obtained from `/api/v1/auth/login`; do not commit or
share it. Each OTA slot is 1.875 MiB, so the application image must fit.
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

These controls do **not** transfer or program an STM32 image. `/api/v1/ota`
continues to update only the ESP32. H4 firmware updates still require the
existing USB/DFU procedure; implementing remote STM32 programming would also
need a bootloader-protocol transport, image validation, verification and a
recovery design.

### Proposed wiring: NanoVNA-H4 and XIAO ESP32-C3/C5/C6

The defaults follow Seeed's official pin maps for the [XIAO ESP32-C3](https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/), [XIAO ESP32-C5](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/), and [XIAO ESP32-C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/). They avoid each board's boot-strapping pins and keep D6/D7 UART0 free. The C3 uses D1 and D10 for STM32 control; C5 and C6 use D4 and D5.

| Signal | NanoVNA-H4 / STM32F303 | XIAO ESP32-C3 | XIAO ESP32-C5 | XIAO ESP32-C6 | Connection |
| --- | --- | --- | --- | --- | --- |
| UART H4 → ESP32 | USART1 TX, PA9 | D2 / GPIO4 (RX) | D9 / GPIO9 (RX) | D9 / GPIO20 (RX) | Crossed 3.3 V UART |
| UART ESP32 → H4 | USART1 RX, PA10 | D3 / GPIO5 (TX) | D10 / GPIO10 (TX) | D10 / GPIO18 (TX) | Crossed 3.3 V UART |
| STM32 boot select | BOOT0 | D1 / GPIO3 | D4 / GPIO23 | D4 / GPIO22 | Through 1 kΩ; add 10 kΩ pull-down from BOOT0 to GND |
| STM32 reset control | NRST | D10 / GPIO10 | D5 / GPIO24 | D5 / GPIO23 | GPIO drives an NPN base through 4.7 kΩ; collector to NRST, emitter to GND |
| ESP32 start/reset | PA4 (H4, confirmed free of VBUS on the target board) | XIAO EN | XIAO EN | XIAO EN | Separate NPN: PA4 through 4.7 kΩ to base, collector to EN, emitter to GND |
| Common reference | GND | GND | GND | GND | Connect grounds |

Use a 100 kΩ base-to-emitter pull-down on each NPN so the reset transistors
stay off while either MCU is starting. Preserve the STM32 board's NRST pull-up
(add 10 kΩ to STM32 3.3 V only if the H4 board lacks one). Do not connect PA4
or GPIO24 directly to the reset/EN pins; the NPN stages isolate the GPIOs and
pull the active-low lines down. Do not connect the boards' power rails together
without checking the exact board power design, and never apply 5 V to a GPIO.

The H4 board definition labels PA4 as USB VBUS (free); use it for ESP32 EN only
if it is electrically isolated from VBUS on the exact board revision. The
target board's PA4 was confirmed free. In `DT_ESP32` builds the H4 initializes
PA4 with a pull-down, while ordinary builds retain its original VBUS input
configuration. Verify BOOT0 and the STM32F303 boot-option configuration for the
exact board as well. BOOT0 is sampled during reset; after the boot-mode
selection delay, the ESP32 returns it low. Resetting with BOOT0 low starts the
flash application.

For browser-based installation and illustrated wiring instructions, see the
[web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/).

## ESP-IDF 6.1.0 build diagnostics

Clean builds for ESP32-C3, ESP32-C5, and ESP32-C6 succeed. The remaining
configuration notices and CMake warnings originate in ESP-IDF under
`$IDF_PATH/components`, not in this project:

- Kconfig bool defaults written as `0`: `components/bt/host/nimble/Kconfig.in:1428`
  and `components/fatfs/Kconfig:240,245`.
- Deprecated hex literal `0` without a `0x` prefix:
  `components/bootloader/Kconfig.projbuild:383,423`,
  `components/bt/common/Kconfig.in:136`,
  `components/bt/host/nimble/Kconfig.in:1023`,
  `components/bt/controller/esp32c3/Kconfig.in:652`,
  `components/esp_hw_support/lowpower/port/esp32p4/Kconfig.p4_rev3_mspi_workaround:6`,
  `components/esp_mm/Kconfig:20`, and `components/openthread/Kconfig:106`.
- ESP32-C3 duplicate Bluetooth rename mappings:
  `components/bt/sdkconfig.rename.esp32c3:4-5`.
- CMake private-include ownership checks in
  `tools/cmake/component_validation.cmake:106,130` report cross-use between
  `components/esp_wifi/wifi_apps/{roaming_app/include,roaming_app/src,include/apps_private}`
  and `components/wpa_supplicant/{src,esp_supplicant/src}`.

These are upstream diagnostics; the project does not patch ESP-IDF or suppress
them globally.

## H4 UART connection

Build the companion H4 image from the root of the
[NanoVNA-DipStick repository](https://github.com/RobertRupa/NanoVNA-DipStick):

```sh
make TARGET=F303 ESP32=1
```

On the H4, open **Settings → Serial** and press **CHANGE** until the
value reads **Serial**. This switches the console to USART1 and saves the
selection; choose **USB** to return to the H4 USB console. Use the baud rate
configured for the ESP32 (default 38400). A fresh H4 configuration in this
build selects Serial by default; an existing saved configuration keeps its
current USB/Serial selection.

Connect common ground and cross the 3.3 V UART lines:

| NanoVNA-H4 / STM32F303 | XIAO ESP32-C3 | XIAO ESP32-C5 | XIAO ESP32-C6 |
| --- | --- | --- | --- |
| USART1 TX, PA9 | D2 / GPIO4 (RX) | D9 / GPIO9 (RX) | D9 / GPIO20 (RX) |
| USART1 RX, PA10 | D3 / GPIO5 (TX) | D10 / GPIO10 (TX) | D10 / GPIO18 (TX) |
| GND | GND | GND | GND |

PA9 and PA10 are the USART1 alternate-function pins in the H4 board definition;
check that the corresponding MCU pads are accessible on the specific unit.
Do not connect 5 V UART signals. For BOOT0, NRST and the H4-to-ESP32 EN
control wiring, see [the proposed pinout above](#proposed-wiring-nanovna-h4-and-xiao-esp32-c3c5c6).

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
| `POST /api/v1/stm32/bootloader` | `{"confirm":true}` selects STM32 system-memory boot mode by setting BOOT0 and pulsing NRST. Does not transfer firmware. |
| `POST /api/v1/stm32/reset` | `{"confirm":true}` resets the STM32 with BOOT0 low so the H4 flash application starts. |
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
flash application. Both requests reset the STM32 and interrupt measurements;
neither sends an image or programs flash.

OTA uses HTTP on the private WPA2 access point rather than TLS. Do not expose
the AP or its control endpoints to an untrusted network.
