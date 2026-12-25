---
name: embedded-webgui-check
description: Inspect and smoke-test the firmware-hosted NanoVNA DipStick Companion WebGUI, including authenticated Settings and Board info views.
---

# Embedded WebGUI validation

Use this skill when changing or checking the WebGUI served by the ESP32 firmware.

Keep all documentation and project files created or edited for this repository in English, including comments, user-facing text, and generated release notes.

## Identify the page under test

- The embedded device page source is `main/webgui.html`; `main/CMakeLists.txt` synchronizes H4 theme data and embeds the resulting HTML in the firmware. A UI change must be rebuilt before validating the device-served page.
- `webflasher/index.html` is a separate installation UI, not the embedded WebGUI. Do not assume the top-level `webgui.html` is the firmware source; follow the component CMake configuration.
- Keep UI routes and payloads aligned with the corresponding handlers in `main/web_server.c`. Treat the API route implementation as authoritative when docs lag behind.

## Smoke-test workflow

1. Identify the target device and local URL; confirm the device is on a trusted network. Use the IDE browser when available to inspect the actual device page and the user-visible layout.
2. Load the page, verify the login flow, main device status, and a normal authenticated navigation path. If testing the Settings panel, expand **Board info** and verify it loads chip/firmware details, memory bars, and partition rows; the server endpoint is `GET /api/v1/board-info` and requires authorization.
3. Check one narrow and one desktop viewport if layout changed. Observe browser console/network errors and confirm API responses correspond to the current firmware; do not expose credentials or bearer tokens in screenshots or notes.
4. Avoid activating controls that change state during a smoke test: OTA upload, STM32 firmware upload/reset/bootloader, credential or Wi-Fi changes, UART settings saves, calibration, scans, or saved-result writes/deletes. Exercise those only when the user asked for the operation and hardware is ready.
5. For source changes, run the target-specific build workflow and verify the resulting image fits its OTA slot. The build performs theme synchronization and needs network access.

## Report

State whether the page came from the live device or a local mock/file, which target and firmware version were used, the views and viewport checked, and any sanitized browser/API errors. Do not claim a hardware UI check from static HTML inspection alone.