# DTAPI serial server

This local peer serves the repository's `sdcard/` directory to the ESP32 SD
file REST endpoints over the existing DTAPI/1 UART protocol. It implements
LIST, STAT, GET, PUT, DELETE, COBS framing, CRC-16, and stop-and-wait acknowledgements.
STAT replies use an ACK whose `offset` is the entry size and whose one-byte
payload contains the same directory flag used by LIST (`0x10` for a directory,
`0` for a regular file).

Install the optional serial dependency and start the server from the project
root, substituting the UART device and baud rate configured in the WebGUI:

```sh
python -m pip install -r tools/dtapi_server/requirements.txt
python -m tools.dtapi_server --port /dev/ttyUSB0 --baud-rate 921600
```

The baud rate defaults to `921600`. `--root /path/to/sdcard` can select another
existing directory; without it, the repository's `sdcard/` is used. The server
accepts the `dtapi file` handshake and then stays connected until interrupted.
File transfers are limited to 8 MiB and paths are limited to 126 UTF-8 bytes;
paths that traverse outside the selected root, including through symlinks, are
rejected. PUT does not replace an existing file unless its request enables
overwrite, and DELETE removes files only (REST deletion additionally requires
`confirm=true`).

## Local WebGUI test adapter

To serve the embedded WebGUI from `main/webgui.html` and connect its SD REST
requests to an in-process DTAPI peer, run this POSIX-only loopback adapter from
the project root:

```sh
python -m tools.dtapi_server.webgui_test --port 8765
```

Open `http://127.0.0.1:8765/` and sign in with the adapter-only test account
`dipstick` / `dipstick`. The adapter binds only to `127.0.0.1`, uses
a pseudo-terminal for the DTAPI/1 exchange, and does not use a physical serial
port or run the ESP32 REST handlers. It supplies mock status/settings and
capabilities responses only to let the page initialize; measurement and
unrelated device controls are not simulated. The default file root remains the
project's `sdcard/` directory, so browse and download it without mutation. For
upload, overwrite, and delete checks, create an isolated root and pass it with
`--root`:

```sh
TEST_ROOT="$(mktemp -d)"
printf 'DTAPI test fixture\n' > "$TEST_ROOT/example.txt"
python -m tools.dtapi_server.webgui_test --port 8765 --root "$TEST_ROOT"
```

The test adapter is intended for local development and must not be exposed to a
network. The host-side automated coverage is:

```sh
python -m unittest tools.test_dtapi_server tools.test_dtapi_webgui
```