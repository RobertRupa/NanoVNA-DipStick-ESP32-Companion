# NanoVNA-H4 connection, wiring and serial

## NanoVNA-H4 (STM32) reset, boot and ESP32 module control

When the BOOT0 and NRST GPIOs are configured, the authenticated WebGUI and REST
API can restart the STM32F303 into its flash application or select system-memory
boot mode. Use **Restart STM32 (NanoVNA-H4 application)** for a normal reboot. The NanoVNA-H4
firmware has an **Enable ESP32 module** toggle under **Settings**, enabled by
default and saved across restarts. Disabling it holds the ESP32 EN line in reset;
enabling it releases reset and starts the coprocessor. This controls its reset
line, not its power supply.

The STM32 firmware update section uploads a raw STM32F303 `.bin` or DfuSe
`.dfu` image from the ESP32 to the NanoVNA-H4 over USART. The WebGUI validates the
DfuSe structure and CRC, then preserves its segment addresses. The updater
requires configured BOOT0 and NRST controls; the ROM bootloader and flash size
are checked before erasing, bytes outside image segments and the final 8 KiB
are preserved, and every affected page is read back and verified. Keep both
boards powered throughout the update. If programming fails after erase begins,
the STM32 stays in its ROM bootloader so the image can be retried. `/api/v1/ota`
continues to update only the ESP32.

The STM32 Flasher uses the native STM32F303 system-memory ROM bootloader.
It does not depend on the installed NanoVNA application firmware or DTAPI.
Stock and compatible custom NanoVNA-H4 firmware should therefore both work,
provided the USART, BOOT0 and NRST connections, power, and bootloader access
are available. Application-specific functions may still require compatible
NanoVNA firmware.

A DfuSe file containing multiple address-ordered segments is one complete
update: select the `.dfu` once rather than uploading its segment `.bin` files
separately. Gaps between DfuSe segments remain untouched. A raw `.bin` is
treated as one segment starting at `0x08000000`.

The confirmed NanoVNA-H4 test target uses a 256 KiB flash map, configured by
`CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB=256`; the updater logs both this override
and the size reported by the STM32 ROM. This is an explicit hardware setting,
not an automatic conversion of the ROM value. For a different NanoVNA-H4, verify its
flash capacity before using the override; set the option to `0` to use ROM
auto-detection or to `128` for a verified 128 KiB unit.

## TCP Serial console

The **Serial** settings panel can enable a TCP console shared with the STM32
UART. TCP is disabled by default; when enabled, the port is configurable from
1024 through 65535. Session-token authentication is enabled by default and can
be toggled in the same panel. With authentication enabled, connect to the
configured port and send `AUTH <session token>` as the first line, using the
current WebGUI session token shown in **Serial** settings. Then send supported
NanoVNA-H4 console commands as newline-terminated ASCII lines and read their console
responses. Commands outside the console allowlist are rejected.

This interface lets compatible external applications or add-on hardware
control the NanoVNA-H4 by acting as clients for its supported console command format.
It is not an unrestricted raw TCP-to-UART bridge. Only one TCP client is served
at a time; additional connections are closed while that client is active.
TCP is unencrypted, including the session-token handshake, so use it only on a
trusted network and do not expose the port to the public internet. Keep the
session token private.

## Tested wiring: NanoVNA-H4 and XIAO ESP32-C3/C5/C6

The defaults follow Seeed's official pin maps for the [XIAO ESP32-C3](https://wiki.seeedstudio.com/XIAO_ESP32C3_Getting_Started/), [XIAO ESP32-C5](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/), and [XIAO ESP32-C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/). They avoid each board's boot-strapping pins and keep D6/D7 UART0 free. The C3 uses D1 and D10 for STM32 control; C5 and C6 use D4 and D5. The S3 defaults use the same pad labels as C5 (D9/D10 for UART and D4/D5 for STM32 controls), with the S3-specific GPIO mapping shown above; the S3 assembly has not been hardware-tested here.

Photos of the tested assembly, showing the XIAO connected to the NanoVNA-H4:

![Front view of the XIAO ESP32 connected to the NanoVNA-H4](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/webflasher/assets/nanovna-xiao-wiring-front.png)

![Back view of the XIAO ESP32 connected to the NanoVNA-H4](https://raw.githubusercontent.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/main/webflasher/assets/nanovna-xiao-wiring-back.png)

| Signal | NanoVNA-H4 / STM32F303 | XIAO ESP32-C3 | XIAO ESP32-C5 | XIAO ESP32-C6 | Connection |
| --- | --- | --- | --- | --- | --- |
| UART NanoVNA-H4 → ESP32 | USART1 TX, PA9 | D2 / GPIO4 (RX) | D9 / GPIO9 (RX) | D9 / GPIO20 (RX) | Crossed 3.3 V UART |
| UART ESP32 → NanoVNA-H4 | USART1 RX, PA10 | D3 / GPIO5 (TX) | D10 / GPIO10 (TX) | D10 / GPIO18 (TX) | Crossed 3.3 V UART |
| STM32 boot select | BOOT0 | D1 / GPIO3 | D4 / GPIO23 | D4 / GPIO22 | Direct connection; no added series resistor or pull-down |
| STM32 reset control | NRST | D10 / GPIO10 | D5 / GPIO24 | D5 / GPIO23 | Direct connection; firmware uses active-low open-drain GPIO |
| ESP32 start/reset | PA4 | XIAO EN | XIAO EN | XIAO EN | Direct connection |
| Common reference | GND | GND | GND | GND | Direct connection |

The table describes the direct signal wiring used by the tested assembly; no
external series resistors, added pull resistors, or transistor stages are
inserted between these pins. The firmware uses an active-low open-drain GPIO
for NRST and selects BOOT0 before pulsing NRST to enter the STM32 bootloader.
This pinout documents the tested NanoVNA-H4/XIAO setup, not a generic interface for
other boards or revisions. It describes signal connections only; follow the
tested assembly's existing power arrangement. Never apply 5 V to a GPIO.

### Power options and C5 battery monitoring

Power wiring is separate from the signal pinout above. On the NanoVNA-H4 revision
described here, `VCC` is the battery-level supply switched by the analyzer's
power switch. To power a XIAO ESP32-C5 from that battery and make its battery
telemetry read the NanoVNA-H4 pack, connect NanoVNA-H4 `VCC` to the XIAO `BAT+` pad and connect
NanoVNA-H4 `GND` to XIAO `GND`. The XIAO then follows the NanoVNA-H4 power switch. The C5
firmware enables the onboard 1:2 battery-sense divider with GPIO26 and samples
it on GPIO6; the WebGUI can report voltage and battery presence. It cannot
report whether the pack is charging because the charger status is not exposed
to the ESP32. This telemetry applies to the C5 battery-sense path, not to the
other XIAO variants.

Confirm the NanoVNA-H4 and XIAO board revisions, pad labels, polarity, and voltage
before connecting anything; the NanoVNA-H4 `VCC` path must actually be switched battery
positive on your revision. `BAT+` is a battery input, not a 5 V input. Disconnect
USB and other supplies while wiring, and do not tie `BAT+` to `VUSB` or another
power rail unless the exact board's power-path documentation permits it.

`VUSB` is the XIAO's USB/5 V input. Connecting NanoVNA-H4 battery-level `VCC` to
`VUSB` does not make it a regulated 5 V rail; verify that the input voltage is
suitable for the exact XIAO revision. If a verified `VCC`-to-`VUSB` setup has
brief voltage dips, a suitable bulk capacitor close to the XIAO may help, but
it cannot correct an out-of-range voltage or an undersized source. A regulated
5 V supply from the NanoVNA-H4 `+5 V` output at U3 may be an alternative only after
checking the exact NanoVNA-H4 revision and confirming U3's current budget can support
the ESP32's radio bursts. Check the rail under load before relying on it.

For browser-based installation and illustrated wiring instructions, see the
[web flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/).

## NanoVNA-H4 UART connection

After startup, the ESP32 waits for 15 seconds without other UART activity before
sending its initial status command. Later state changes are coalesced and sent
only after 15 seconds without another UART operation or status report. If the
status has not otherwise changed, the ESP32 sends a refresh after 25 seconds
without a successful report, once the UART has also been idle for 15 seconds.
The CR-terminated command follows the NanoVNA-H4 DTAPI form
`dtapi status <wifi-mode> <rssi-percent> <idle|busy> <source>`; its field
semantics, example, and signal thresholds are documented in [the
ESP32-to-NanoVNA-H4 status protocol specification](https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/blob/main/docs/esp32-h4-status.md).

This repository implements only the ESP32 sender. Use NanoVNA-H4 firmware
whose DTAPI includes the `status` receiver; valid updates are accepted silently.

Build the companion NanoVNA-H4 image from the root of the
[NanoVNA-DipStick repository](https://github.com/RobertRupa/NanoVNA-DipStick):

```sh
make TARGET=F303 ESP32=1 DTAPI=1 SD_ASSETS=1
```

### SD card file access

With a supported SD card fitted to the NanoVNA-H4, build and install analyzer
firmware that includes the `DTAPI/1` file service and SD assets support. The
tested implementation is available in the
[`feature/serial-dtapi-with-sd-assets` branch](https://github.com/RobertRupa/NanoVNA-DipStick/tree/feature/serial-dtapi-with-sd-assets).
The documented NanoVNA-H4 build enables both with `DTAPI=1 SD_ASSETS=1` in the
command shown above. The SD card remains attached to the NanoVNA-H4; the ESP32
acts as a WebGUI/API bridge and does not mount local storage.

After connecting to the Companion WebGUI, open **NanoVNA-H4 SD card files** to
browse directories, download a selected file, or upload a local file into the
current directory. Files are limited to 8 MiB and SD paths to 126 UTF-8 bytes;
replacing or deleting a file requires explicit confirmation. Deletion requires
the peer's DTAPI DELETE extension (`0x08`); the interface does not format cards
or create directories. File operations use the binary `dtapi file` session and
share the NanoVNA-H4 UART with other operations. See [WebGUI and REST API](WebGUI-and-REST-API#sd-card-file-api)
for authenticated routes, request examples, and path constraints.

To upload or update repository SD assets from a computer, run
`python tools/update_sdcard.py --base-url http://192.168.4.1` from the project
root. The developer script defaults to the WebGUI credentials `dipstick` /
`dipstick`; set `DIPSTICK_PASSWORD` in the environment to use another password.
It checks each destination directory and creates and rechecks missing folders
from parent to child before uploading files sequentially; matching paths are
overwritten and transient SD/H4 busy `503` responses are retried up to twice.
Automatic creation requires H4 peer firmware with the DTAPI `MKDIR` extension
(`0x09`); older peer firmware cannot perform this operation. The updater does not
delete remote-only files. The WebGUI file panel still does not create folders.

After login, the authenticated WebGUI reads the global NanoVNA-DipStick theme
index, selected theme profile, and bitmap-font atlas/metrics set from the same
NanoVNA-H4 SD card. These resources style the shared responsive views; they do
not create a second LCD menu or framebuffer. Short labels use the larger SD
bitmap font, glyph overhangs are preserved without changing text spacing, and
the vertical sidebar toggle retains browser text for its layout. The browser
uses the existing `GET /api/v1/sd/file` route, makes requests sequentially over
the shared UART, and displays a full-screen progress overlay during actual SD
reads; browser cache hits do not block the WebGUI. SD routes wait up to 180
seconds for an in-progress H4 operation to release the lock before returning a
busy response. After the first successful read, raw assets are stored in
origin-scoped browser `IndexedDB` and reused after page refreshes. Parsed data
and decoded atlases remain in memory for the current page; logout clears that
memory but retains the non-sensitive browser cache. **Reload SD assets** beside
the theme selector clears the saved copy and reads updated files from the SD
card; the button is hidden after a successful load and remains available while
loading or when recovery is needed. If browser storage is unavailable or a
cached resource is invalid, the WebGUI uses the existing SD read and validation
path. Compatible original files in `sdcard/dipstick/fonts/` remain on the card,
but are not downloaded by the theme loader. No ESP32 startup copy, new firmware endpoint, or DTAPI
protocol change is required. Missing, invalid, or unsupported resources leave
the embedded fallback theme and readable text active and can be retried. See
[WebGUI and REST API](WebGUI-and-REST-API#global-lcd-design-system-and-sd-theme-assets)
and [`sdcard/companion/README.md`](../../sdcard/companion/README.md) for the
profile contracts, bundle build, and fallback details.

The **SD card applications** menu reads the app IDs from
`companion/apps/manifest.json` and each app's metadata from its local
`companion/apps/<app-id>/manifest.json`, through the same NanoVNA-H4 DTAPI file
service. Copy the central catalog as well as the package folders to the card;
the WebGUI ignores installed folders not listed in the catalog and skips listed
apps whose package or manifest is missing or invalid. It does not fetch app
sources from GitHub at runtime. This repository provides public **Wiki** at `companion/apps/wiki/`,
public **Electrical KB** and **HAM KB** at
`companion/apps/electrical-kb/` and `companion/apps/ham-kb/`, and login-required
**DipDesk** at `companion/apps/dipdesk/`. Regenerate them with
`python -B tools/package_sd_apps.py` and copy the central
`sdcard/companion/apps/manifest.json` plus the complete generated app
directories to the H4 card. The packages are built from `docs/wiki/`,
`docs/electrical-kb/`, `docs/ham-kb/`, and `main/dipdesk.html`, which remain the
canonical sources. Wiki, Electrical KB and HAM KB are available before
login; DipDesk appears after login.
Electrical KB is an offline electronics reference with local resistor decoders
and diagrams; it has no firmware fallback or device API bridge. Public apps run
in a sandboxed iframe without the WebGUI token; protected reads use a short-lived,
read-only capability limited to that app. The Wiki shortcut prefers its SD
package and retains the shorter embedded `/wiki` fallback with matching topic
and section IDs. DipDesk is available only
from its SD package; `/dipdesk` is not served by firmware, and
`main/dipdesk.html` is only its packaging source. Sandboxed app resource
responses allow CORS reads from the opaque frame origin without exposing the
WebGUI token. Loading SD app resources shares the analyzer UART and can wait
behind other H4 operations.
See [SD card web applications](WebGUI-and-REST-API#sd-card-web-applications)
for the manifest, API endpoints, supported files, and host message bridge. The
offline Wiki contains model/revision cards, local original diagrams, one
generic NanoVNA family photograph under CC BY-SA 4.0 (its exact model/revision
is not identified by the source), and full DipStick installation, recovery,
calibration, SD-storage, and Companion troubleshooting guides; see
[`docs/wiki/`](../../docs/wiki/) for the canonical content and
[project overview](Overview#offline-rf-wiki) for its scope and media notes.

### UART baud rate

On the NanoVNA-H4, open **Settings → Serial** and press **CHANGE** until the
value reads **Serial**. This switches the console to USART1 and saves the
selection; choose **USB** to return to the NanoVNA-H4 USB console. The ESP32 defaults to
921600 baud when no baud rate has been saved; the WebGUI offers 24 rates from
300 through 3,000,000 baud. A rate selected in the WebGUI is saved to ESP32 NVS
and restored across restarts. Direct REST API changes are temporary by default;
include `"persist":true` to save a rate across restarts. Set both ends to the same rate. A fresh NanoVNA-H4
configuration in this build selects Serial by default; an existing saved
configuration keeps its current USB/Serial selection. See [WebGUI and REST API](WebGUI-and-REST-API#endpoints)
for the complete list of supported rates.

Connect common ground and cross the 3.3 V UART lines:

| NanoVNA-H4 / STM32F303 | XIAO ESP32-C3 | XIAO ESP32-C5 | XIAO ESP32-C6 | XIAO ESP32-S3 |
| --- | --- | --- | --- | --- |
| USART1 TX, PA9 | D2 / GPIO4 (RX) | D9 / GPIO9 (RX) | D9 / GPIO20 (RX) | D9 / GPIO8 (RX) |
| USART1 RX, PA10 | D3 / GPIO5 (TX) | D10 / GPIO10 (TX) | D10 / GPIO18 (TX) | D10 / GPIO9 (TX) |
| GND | GND | GND | GND | GND |

PA9 and PA10 are the USART1 alternate-function pins in the NanoVNA-H4 board definition;
check that the corresponding MCU pads are accessible on the specific unit.
Do not connect 5 V UART signals. For BOOT0, NRST and the NanoVNA-H4-to-ESP32 EN
control wiring, see [the tested pinout](H4-Connection-and-Wiring#tested-wiring-nanovna-h4-and-xiao-esp32-c3c5c6).

ESP32 UART transactions are serialized through a dedicated worker and queue,
so HTTP/NanoVNA-H4 request tasks do not read or write the STM32 UART directly. The
worker is pinned to core 1 on dual-core ESP32-C5; ESP32-C3 and ESP32-C6 have one
CPU core, so they use the same worker task on core 0 rather than a separate
physical CPU. Router connection attempts scan all channels and prefer the
strongest matching AP, retry transient disconnects up to three times, and
report authentication/security failures separately from DHCP timeouts.
