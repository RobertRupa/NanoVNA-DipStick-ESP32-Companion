# WebGUI and REST API

## WebGUI

### Login and session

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

### Settings

The authenticated **Settings** panel groups four device areas:

- **Board info** reports the chip, firmware, uptime, reset reason, heap, PSRAM,
  UART, and flash partitions. Its CPU bar represents clock frequency relative
  to the chip's rated maximum, not workload; the heap bar shows heap usage and
  each partition bar shows its share of flash capacity.
- **Wi-Fi** scans for nearby router networks, connects to a selected or manually
  entered SSID, refreshes connection status, or forgets the saved network and
  returns the device to its setup access point.
- **ESP32 firmware OTA** accepts the raw application image for the device's
  exact chip target; do not upload a merged factory image through OTA.
- **Serial** controls the ESP32 USB Serial/JTAG console and optional TCP console
  shared with the STM32 UART. TCP is disabled by default and supports one
  client; session-token authentication is enabled by default and can be
  configured in this panel. The token is masked by default. TCP is unencrypted
  and should be used only on a trusted network.

### Router Wi-Fi setup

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

### Security considerations

The Wi-Fi password is sent to the device over plain HTTP and NVS encryption is
not enabled by this project. Configure the device only from a trusted local
network; do not expose the WebGUI/API to the internet, and enable flash/NVS
encryption separately if protection against physical flash reads is required.

## REST API reference

### Authentication and endpoint list

Every authenticated feature route below requires the session Bearer token. The public login
route exchanges the username/password for a random token; `/api/v1/status`
remains public and reports whether default WebGUI credentials are still
active, including the default username.

At startup the ESP32 queries the H4 over UART for its `DTAPI/1 CAPS` response
before starting the HTTP server. The authenticated capabilities endpoint uses
the latest successful response, and the WebGUI builds its selectors and feature
panels from the reported bands, modes, regions, and supported functions.

#### Endpoints

| Method and route | Purpose and body/query |
| --- | --- |
| `GET /api/v1/status` | Public ESP target/version and UART settings; reports default-credential state (and its username) and STM32-control availability. |
| `POST /api/v1/auth/login` | Public login: `{"username":"dipstick","password":"dipstick"}` returns a session Bearer token. |
| `POST /api/v1/auth/credentials` | Authenticated update: `{"username":"newname","password":"newpassword"}`; requires 1–32 allowed login characters and an 8–63 character printable-ASCII password. Returns a replacement session token. |
| `GET /api/v1/wifi/status` | Authenticated Wi-Fi state, saved SSID, DHCP IP and hostname; never returns a password. |
| `GET /api/v1/wifi/scan` | Authenticated scan of up to 20 visible networks, strongest duplicate SSID first; returns SSID, RSSI and security type only. Available while the setup AP is active; scan results are not saved. |
| `POST /api/v1/wifi/connect` | Authenticated router setup: `{"ssid":"Home Wi-Fi","password":"router-secret"}`. Saves credentials only after connection and mDNS succeed; returns the next URL and DHCP IP. An empty password is allowed for open networks. |
| `POST /api/v1/wifi/forget` | Authenticated removal: `{"confirm":true}` clears saved router credentials and returns to the setup AP after the response. |
| `POST /api/v1/uart/baud` | `{"baud":38400}` changes the ESP32 UART to one of 9600, 19200, 38400, 57600, or 115200 baud until restart. Optional `"persist":true` saves it across restarts. Configure the H4 to match. |
| `GET /api/v1/capabilities` | H4 band profiles and frequency limits, modes, ITU regions, current selection, calibration state, and supported feature flags, including `loss`, `filter`, `choke`, and `sd_files`. |
| `GET /api/v1/sd/files` | Lists files from an H4 SD card when its `DTAPI/1 CAPS` advertises `sd_files`. |
| `POST /api/v1/sd/read` | `{"name":"ESP32.INI"}` downloads a safe-named file as `application/octet-stream`; files over 4096 bytes are rejected. |
| `POST /api/v1/sd/import` | `{"confirm":true}` reads and validates `ESP32.INI`, then applies Wi-Fi credentials and/or a persistent UART baud rate. The response never includes credentials. |
| `POST /api/v1/scan` | Single scan: `{"band_id":5,"region_id":2,"mode_id":0,"points":201}`. Optional `start_hz` and `stop_hz` must be supplied together and stay inside the selected band. |
| `POST /api/v1/scan` | Multi-scan: `{"band_ids":[0,1,2],"region_id":2,"mode_id":0,"points":51}`. Up to 10 band IDs; at most 51 points per band. |
| `POST /api/v1/tune` | `{"frequency_hz":14200000}` returns SWR and R/X at the requested frequency. |
| `POST /api/v1/chart` | DipDesk S21 loss/gain: `{"kind":"loss","start_hz":1000000,"stop_hz":30000000,"points":201}`. Returns indexed `frequency_hz` / `loss_db` samples. |
| `POST /api/v1/filter` | DipDesk filter check: `{"start_hz":1000000,"stop_hz":30000000,"points":201}`. Returns filter summary and indexed `frequency_hz` / `level_db` samples. |
| `POST /api/v1/choke` | DipDesk choke check; no body required. Returns the measured bands and blocking/impedance values, with null readings for unavailable bands. |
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

#### DipDesk DTAPI measurement contract

The three DipDesk endpoints use the authenticated, serialized H4 operation
queue and allow up to 180 seconds for a measurement. The ESP32 validates every
response before returning JSON: sample counts and zero-based indices must match
the request, frequencies must be strictly increasing and remain in range, and
each response must terminate with `END` and no trailing data. The H4 should
advertise `loss`, `filter`, and `choke` in its `DTAPI/1 CAPS` feature list.

The H4 command and response records expected by the ESP32 are:

- `dtapi chart loss <start_hz> <stop_hz> <points>` returns `DTAPI/1 LOSS`,
  `T,loss`, then `P,<index>,<frequency_hz>,<loss_db_x100>` records and `END`.
- `dtapi filter <start_hz> <stop_hz> <points>` returns `DTAPI/1 FILTER`, one
  `F,<type>,<peak_db_x100>,<peak_hz>,<notch_hz>,<pass_low_hz>,<pass_high_hz>`
  summary record, then `P,<index>,<frequency_hz>,<level_db_x100>` records and
  `END`.
- `dtapi choke` returns `DTAPI/1 CHOKE`, then one
  `P,<index>,<band_name>,<valid>,<blocking_db_x100>,<impedance_ohms>` record
  per band and `END`. `valid` is `0` or `1`; invalid readings use zero numeric
  placeholders and become JSON nulls.

All frequency and index fields are unsigned decimal integers; dB values are
signed decimal hundredths. The filter type and impedance are decimal integers.
Malformed, truncated, out-of-order, or extra records are reported as an H4
protocol error instead of being presented as measurement data.

#### H4 SD-card DTAPI contract

The SD routes are authenticated and available only when the H4 advertises
`sd_files`. They use the serialized H4 operation queue and allow at least 30
seconds for each SD operation. File names are restricted to 1–48 ASCII letters,
digits, periods, underscores, or hyphens; directory separators and `.`/`..`
are rejected. The listing is limited to 32 entries. Downloads are limited to
4096 bytes and are not cached by the browser or ESP32 response.

The H4 commands and responses are:

- `dtapi sd list` returns `DTAPI/1 SDFILES`, zero or more
  `F,<filename>,<size_bytes>` records, and `END`.
- `dtapi sd read <filename>` returns `DTAPI/1 SDFILE`, `N,<filename>`,
  `S,<size_bytes>`, one or more `D,<base64_chunk>` records for non-empty files,
  and `END`. Chunks are concatenated before Base64 decoding. The decoded byte
  count must exactly match `S`; padding is allowed only at the end. Empty files
  have no `D` record. No trailing records are accepted.

`ESP32.INI` is a UTF-8/ASCII-compatible, 1024-byte maximum file with this
supported subset (comments begin with `#` or `;`):

```ini
[wifi]
ssid=Home Wi-Fi
password=router-secret

[serial]
uart_baud=115200
```

The `[wifi]` section is optional, but `ssid` and `password` must appear
together; an empty password selects an open network. The `[serial]` section is
optional; `uart_baud` accepts 9600, 19200, 38400, 57600, or 115200. Unknown,
duplicate, malformed, or invalid fields reject the entire file before changes
are applied. Wi-Fi credentials are stored through the normal Wi-Fi connection
flow and are never included in the import response. A baud value is saved in
ESP32 NVS and changes the UART immediately; configure the H4 to the same rate.
If the Wi-Fi connection fails after the baud change, the ESP32 restores the
previous baud. These routes do not change the WebGUI login or access-point
password.

When feature discovery fails, expand **NanoVNA-H4 controls** and use **Test H4
serial link** to send the read-only `version` command independently of the
capabilities parser. A timeout means no valid shell response arrived; verify
the H4 is in `Serial` mode, uses 38400 baud, and has crossed TX/RX plus common
ground to the ESP32.

### Request examples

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
