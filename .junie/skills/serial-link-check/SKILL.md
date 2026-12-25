---
name: serial-link-check
description: Diagnose ESP32 USB serial, the ESP32-to-NanoVNA-H4 UART link, and the optional authenticated TCP serial console.
---

# Serial and H4 link checks

Use this skill to diagnose serial logs, H4 command timeouts, the WebGUI serial settings, or the optional TCP console. First determine which of the three interfaces is being tested; they are not interchangeable.

Keep all documentation and project files created or edited for this repository in English, including comments, user-facing text, and generated release notes.

## Identify and check the link

1. **ESP32 USB serial/JTAG:** use the board's actual port and matching ESP-IDF target for boot logs or the monitor. Do not write flash just to collect logs; unplug/replug or reset only when the user authorized it.
2. **ESP32 ↔ H4 UART:** verify common ground and crossed 3.3 V lines (H4 USART1 TX/PA9 → board RX; H4 USART1 RX/PA10 → board TX), using the target-specific pin map in the README. Never apply 5 V to an ESP32 GPIO. Confirm H4 **Settings → Serial** is set to `Serial`; an existing H4 configuration may retain `USB`.
3. Read the current ESP32 baud from `GET /api/v1/status` or the authenticated WebGUI serial settings before diagnosing a timeout. The project default is 115200 baud and supported runtime rates are 9600, 19200, 38400, 57600, and 115200; both ends must match. The README's tested H4 diagnostic path mentions 38400, so report the observed configuration rather than assuming either rate.
4. Use WebGUI **Test H4 serial link** (the read-only `version` command) as the first protocol check. A timeout means no valid shell response arrived; check H4 Serial mode, matching baud, crossed TX/RX, ground, and the configured GPIOs before changing settings.
5. **TCP serial console:** inspect authenticated `GET /api/v1/serial/settings` first. TCP is disabled by default, uses port 2323 by default, and requires session-token authentication by default. When enabled with auth, the first line is `AUTH <session-token>`; then send only documented, allow-listed, newline-terminated H4 console commands. This is not a raw unrestricted UART bridge.

## Safety

- TCP and WebGUI traffic are unencrypted HTTP. Use a trusted local network only; never expose the console port publicly or reveal its token in logs, screenshots, URLs, or chat.
- Do not use `POST /api/v1/serial/settings` or `/api/v1/uart/baud` as a read-only test. Such changes persist settings or alter the active link; get explicit approval and record the previous settings first.
- Do not run arbitrary H4 commands. Use the UI's read-only `version` test or commands explicitly permitted by the project's allowlist.

## Host-side protocol tests

When validating serial parser/settings code without hardware, run the existing native test harnesses. Keep generated binaries in an ignored `build-*` directory, not under `tools/`:

```sh
mkdir -p build-host-tests
cc -std=c11 -Wall -Wextra -Werror \
  tools/test_serial_console_protocol.c main/serial_console_protocol.c \
  -o build-host-tests/test_serial_console_protocol
build-host-tests/test_serial_console_protocol
cc -std=c11 -Wall -Wextra -Werror \
  tools/test_serial_console_settings.c main/serial_console_settings.c \
  -o build-host-tests/test_serial_console_settings
build-host-tests/test_serial_console_settings
```

These tests validate protocol/settings logic only; they do not prove the physical UART wiring, H4 mode, or TCP reachability.