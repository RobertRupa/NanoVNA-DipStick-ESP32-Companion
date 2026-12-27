# Local DTAPI and SD card testing

Use this skill to run the Python DTAPI peer, exercise its file protocol, or open
the embedded WebGUI against a loopback REST adapter backed by the local peer.
Keep repository documentation and user-facing instructions in English.

## Identify the test path

- The serial peer is `tools/dtapi_server/`; by default it serves the repository
  `sdcard/` directory and connects to an actual UART port.
- The local WebGUI adapter is `tools/dtapi_server/webgui_test.py`. It serves
  `main/webgui.html` and sends SD REST operations through a pseudo-terminal to
  the Python DTAPI peer.
- The local adapter is not the ESP32 REST implementation in `main/web_server.c`
  and does not emulate NanoVNA-H4 measurements, settings writes, or hardware.
  It is POSIX-only and binds strictly to `127.0.0.1`.

## Run automated tests

From the project root, run:

```sh
python -m unittest tools.test_dtapi_server tools.test_dtapi_webgui
```

These tests cover DTAPI framing, storage boundaries, the pty handshake and
transfers, and authenticated local REST-to-DTAPI requests. They use temporary
directories and do not write to the repository's `sdcard/`.

## Run the local WebGUI adapter

To browse the repository's card contents without modifying them, run:

```sh
python -m tools.dtapi_server.webgui_test --port 8765
```

Open `http://127.0.0.1:8765/`. The adapter's test login defaults to
`dipstick` / `dipstick`; these are local mock credentials, not the
ESP32 login. The page uses mock initialization responses and the adapter
forwards only SD list, download, upload, and delete requests through DTAPI/1.

For writes, use an isolated temporary directory rather than the project card:

```sh
TEST_ROOT="$(mktemp -d)"
printf 'DTAPI test fixture\n' > "$TEST_ROOT/example.txt"
python -m tools.dtapi_server.webgui_test --port 8765 --root "$TEST_ROOT"
```

With the page open, use the SD card panel to verify the fixture appears, can be
downloaded, and can be removed only after confirming the delete prompt. Upload
a new file into this throwaway root to check creation and overwrite
confirmation. Do not exercise file mutations against the default repository
`sdcard/` root unless the user specifically requests changing those assets.

The IDE Browser may show the login page, but follow its credential-handling
rules: do not enter credentials that the user has not supplied. In that case,
report that browser interaction stopped at login; the automated integration
tests still validate the authenticated REST and DTAPI path.

## Test against an actual ESP32 UART

Install the optional dependency, then run the serial peer using the UART port
and baud rate configured in the WebGUI:

```sh
python -m pip install -r tools/dtapi_server/requirements.txt
python -m tools.dtapi_server --port /dev/ttyUSB0 --baud-rate 921600
```

Use `--root /path/to/sdcard` to select another existing directory. Stop the
peer with Ctrl+C. This path requires the target ESP32, UART wiring, and a
compatible DTAPI peer; the local loopback adapter does not validate any of
those hardware conditions. Older STM32 firmware may not implement the DELETE
extension even when listing, download, and upload work.

## Report

State whether the page came from the loopback adapter or a live ESP32, the root
used, and whether it was disposable or the repository `sdcard/`. Report the
automated test command and any UI actions completed. Do not claim a hardware
test from the loopback adapter, or claim authenticated browser interaction if
the page remained at its login screen.