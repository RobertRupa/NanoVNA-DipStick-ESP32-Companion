---
name: esp32-flashing
description: Safely select and install the matching NanoVNA DipStick Companion firmware by USB, the web flasher, or authenticated OTA.
---

# ESP32 firmware flashing

Use this skill only when the user asks to flash, recover, or update an ESP32 board.

Keep all documentation and project files created or edited for this repository in English, including comments, user-facing text, and generated release notes.

## Choose the correct image and method

1. Identify the physical chip/board, serial port or network address, current firmware state, and whether the requested update changes only the app or also the bootloader/partition table. Never infer the target from an old build-directory name.
2. Match the image to the exact ESP-IDF target: XIAO C3=`esp32c3`, C5=`esp32c5`, C6=`esp32c6`, S3=`esp32s3`. Verify the build's `sdkconfig`, flash profile, partition table, and generated `flash_args` before writing anything.
3. Prefer OTA only for an app-only update on a running, reachable device. OTA accepts the raw `nanovna_dipstick_companion.bin`, not a merged factory image. It cannot update a bootloader or partition table; use USB for those changes or for recovery.

## USB procedures

- For a correctly configured C3/C6/S3 build, the README's standard ESP-IDF procedure is `idf.py -p PORT flash monitor`.
- For XIAO ESP32-C5, `tools/esp32/flash_xiao_c5_usb.sh PORT` rebuilds `build-xiao-c5`, writes all entries from its `flash_args` (including bootloader and partition table), then requests a watchdog reset. Before running it, verify that this build is the intended C5 8 MiB profile and that `PORT` is the board's actual port.
- `tools/esp32/enter_xiao_bootloader_usb.sh TARGET PORT` supports C3/C5/C6 and only requests ROM download mode / reads chip ID; it does not write flash. It does not support S3. If USB auto-download is unavailable, follow the board's BOOT/RESET procedure rather than improvising a strap sequence.
- Do not run `erase-flash`, erase sectors, or write an image from another target unless the user explicitly requested that destructive recovery step and its consequences were confirmed.

## OTA and web flasher

- OTA requires the device's running app, its trusted local Wi-Fi network, a valid session token, and an app image that fits the board's OTA slot (1.875 MiB on C3/C6; 3.875 MiB on C5/S3). Check the target and size before upload.
- The authenticated endpoint is `POST /api/v1/ota` with `Content-Type: application/octet-stream` and the raw app image. Treat OTA as a state-changing operation and do not send it as a smoke test.
- For the browser web flasher, inspect `webflasher/manifest.json` and confirm its selected board/image before authorizing a write. A complete tagged release contains `dipstick-xiao-esp32c3-factory.bin`, `dipstick-xiao-esp32c5-factory.bin`, `dipstick-xiao-esp32c6-factory.bin`, `dipstick-xiao-esp32s3-factory.bin`, and `nanovna-dipstick-webflasher-<tag>.zip`; the ZIP includes the standalone site and all four factory images. Release factory images are merged with their bootloader, partition table, and app; do not substitute them for the raw app image required by OTA.
- OTA and the local WebGUI/API use plain HTTP on the private network. Do not expose them or the TCP serial port to an untrusted network; never print or save a session token in logs.

## Verify and report

After the device restarts, verify it comes out of ROM download mode, inspect serial boot output, and check `GET /api/v1/status`; when authorized, also verify `/api/v1/board-info` reports the expected chip, flash size, and running partition. Report the exact image/build profile and whether the operation was app-only OTA or a full USB write. Do not claim success based only on the flasher's upload response.