# Install and update firmware

This guide covers the **ESP32 Companion** only. The NanoVNA-H4 runs separate
STM32 firmware; model-specific DipStick selection, calibration, installation,
and recovery are covered by the [Wiki](Overview#offline-rf-wiki).
Updating one processor does not install firmware on the other.

## Flash the ESP32 firmware

Use the firmware built for the exact chip variant on your board: `esp32c3`,
`esp32c5`, `esp32c6`, or `esp32s3`. The `.bin` file is the ESP32 coprocessor firmware;
it does not update the NanoVNA-H4 firmware.

### Web flasher release selection

The [Companion project website](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/project.html) provides a public overview of supported boards, features and documentation. The WebFlasher remains the dedicated installation page.

Open the [Web Flasher](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/) in Chrome or Edge over HTTPS. The USB installer lists published stable GitHub Releases with factory firmware and selects the newest one by default. Choose an older release before connecting if you need to downgrade. A shareable URL can include `?release=v0.4.0`.

Each release is matched to its actual attached factory images; an ESP32 target without an image in that release cannot be flashed with a different chip image. The ESP Web Tools installer detects the chip family after connecting. The published site serves a generated release catalog, manifests, and factory images from the same origin. It displays the WebFlasher build ref, commit and build time separately from the selected firmware. If the catalog or requested manifest is unavailable, USB installation stays disabled; no unknown or different version is installed.

The USB web flasher requires a compatible browser, Web Serial, and a USB data cable. The standalone release ZIP includes a one-version catalog and local firmware. Serve the extracted directory over localhost (or HTTPS); ESP Web Tools still requires its external script.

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
