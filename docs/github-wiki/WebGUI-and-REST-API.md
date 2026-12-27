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

### Global LCD design system and SD theme assets

The NanoVNA-DipStick LCD design system is the shared visual foundation for all
firmware-hosted WebGUI views and states. The page has local navigation for
Measurements, NanoVNA-H4 controls, SD files, and Settings; it does not render a
parallel LCD menu, screen Canvas, or framebuffer. Existing login, measurement,
OTA, app catalog, and SD-file features keep their API contracts.

After authentication, a progress loader reads the theme index, bitmap-font
index, selected theme profile, and one font-density set from the NanoVNA-H4 SD
card. During an actual SD fetch it becomes a full-screen overlay; browser-cache
hits do not block the WebGUI. Requests use the existing authenticated
`GET /api/v1/sd/file?path=...` route and are sequential because SD operations
share the DTAPI/UART transaction path. SD routes wait up to 180 seconds for an
in-progress NanoVNA-H4 operation to release the shared lock before returning a
busy response. No firmware endpoint or DTAPI protocol operation is added.

The index is `sdcard/companion/theme/dipstick/index.json` and lists five theme
profiles. Each directory provides `theme.css`, `theme.json`,
`design-tokens.json`, `layout.json`, `screens.json`, and `controls.json`.
Design-token, layout, and control files use the shared v2 contracts for global
colors, typography roles, responsive layout, view labels, and component
variants; `theme.css` contains global `:root` tokens rather than an LCD-only
selector. `screens.json` provides labels for the four local views, not a
second-screen rendering model.

`sdcard/companion/fonts/fonts.json` selects the `1x` or `1.5x` bitmap font set.
Its PNG atlases and JSON metrics support short labels through a shared DOM
typography component; labels use the larger `dt_font_big` atlas and compact
buttons use the complete `dt_font_body` glyph set. Readable semantic DOM text
remains available to assistive technology and is used for longer content and
form controls; the vertical sidebar toggle keeps browser text to preserve its
layout. The font metrics express `lineHeight` in logical CSS pixels and glyph
bounds, offsets, and advances in physical atlas pixels, which the renderer
scales by the selected density. Glyph bitmap bounds are rendered separately
from advance widths, so left and right overhangs do not get clipped or change
text spacing. Compatible original LCD `.FNT` files remain in
`sdcard/dipstick/fonts/`, but
the browser does not fetch them as part of theme loading or use `@font-face`.
The **Font size** control in the page header is available before login and
offers 16, 18, 20, 22, 24, 28, and 32 px; the default is 18 px. The selected
size is saved in browser storage for the WebGUI origin and scales browser text
and bitmap labels. It does not change text inside SD-app iframes or browser
zoom.

After the first successful read, raw theme and typography assets are persisted
in origin-scoped browser `IndexedDB` and reused after page reloads. Parsed
profiles and decoded atlases remain in memory for the current page; logout
clears that in-memory state but retains the non-sensitive browser cache. The
**Reload SD assets** button beside the theme selector clears the persisted copy
and reads the latest files from the H4 card; it is hidden after a successful
load and remains available while loading or when recovery is needed. If browser
storage is unavailable or a cached asset fails validation, the loader falls
back to the existing authenticated SD route and validates the fetched data
before use. A missing, malformed, oversized, or unsupported resource keeps the
embedded fallback theme and readable text active and offers a retry. The checked-in `main/webgui.html`
is a shell template; `tools/build_webgui.py` combines ordered styles,
components, core modules, and feature views into one HTML document.
`main/CMakeLists.txt` validates theme resources, synchronizes H4 palette data,
and embeds the completed page; browsers do not request extra UI files from
firmware. See [`sdcard/companion/README.md`](../../sdcard/companion/README.md)
for the asset layout and regeneration procedure.

### SD card web applications

The `/api/v1/apps` endpoint reads the `dipstick-app-catalog-v1` catalog at
`companion/apps/manifest.json` and loads each listed app's local
`companion/apps/<app-id>/manifest.json` for its display metadata. Only apps
listed in the central catalog are shown; missing packages and malformed or
incomplete package manifests are skipped. A missing central catalog yields an
empty app list, while a malformed or unsupported catalog returns an error.
Catalog `gitUrl` values identify sources for local refresh only; the device
does not download app files from GitHub at runtime. Before login, the WebGUI
shows valid apps whose package manifest sets `"requiresLogin": false`; after
login it also shows valid protected apps. The contract, example folder, and
installation instructions are in
[`sdcard/companion/apps/README.md`](../../sdcard/companion/apps/README.md).
The app catalog and the Wiki/Electrical KB/HAM KB/DipDesk shortcuts are grouped in a
right-hand sidebar. Use its edge control to hide or reopen the sidebar; its
expanded state is reflected to assistive technology, and hidden contents are
removed from keyboard navigation.

The entry page and local assets are served directly from the NanoVNA-H4 SD card
through the existing DTAPI file service. The WebGUI runs each app in an iframe
with `sandbox="allow-scripts"` and no `allow-same-origin`; it does not pass its
session token to the frame. Public app resources are readable without login.
Firmware checks `requiresLogin` on each protected resource request, rejects
traversal, confines reads to that app's directory, and never enables writes on
the app routes. App resource responses include `Access-Control-Allow-Origin: *`
so sandboxed app JavaScript with an opaque `null` origin can fetch its resources;
the read-only routes do not accept WebGUI credentials. The host can issue a
read-only capability for one protected app; it expires after 10 minutes, and at
most eight capabilities may be active at once. These reads share the
NanoVNA-H4 UART with other DTAPI operations and may wait behind an operation
already in progress. This adds no DTAPI file-protocol operation and does not
change `webflasher/`.

The WebGUI shortcuts open the SD packages `wiki`, `electrical-kb`, `ham-kb`,
and `dipdesk` when those valid manifest entries are present. Wiki, Electrical
KB, and HAM KB are public and appear before login; DipDesk is listed after
login and is available only from its SD package. If Wiki is missing or cannot
be opened, the shortcut and running-app panel retain a link to the
firmware-hosted `/wiki` fallback, which has the same topics/section IDs and
shorter articles. Electrical KB, HAM KB, and DipDesk have no firmware fallback.
The SD packages are generated from `docs/wiki/`, `docs/electrical-kb/`,
`docs/ham-kb/`, and `main/dipdesk.html` by `python -B tools/package_sd_apps.py`
and copied to `companion/apps/wiki/`, `companion/apps/electrical-kb/`,
`companion/apps/ham-kb/`, and `companion/apps/dipdesk/` on the H4 card. To
regenerate HAM KB without rewriting the other generated apps, run
`python -B tools/package_sd_apps.py --ham-kb-only`. HAM KB is an English offline
amateur-radio reference with local topic navigation and search. Its selector
lists only the `global`, `eu`, and `pl` packs in the app's local region index;
articles and illustrations load from the SD package, while external citations
are links only. Regional regulatory summaries state their jurisdiction, review
date, and official sources, and are educational guidance rather than legal
advice or authorization to transmit. Electrical KB is a self-contained
electronics reference with offline articles, resistor decoders, and local
illustrations; it does not call device APIs or use the DipDesk host bridge.
HAM KB’s global articles also include antenna construction and offline
calculators, AM/FM receiver/transmitter concepts, communication-protocol
decoding, a local Morse encoder/audio tool, and repeater architecture and
operating guidance. Broadcast, aeronautical, and PMR examples are receive-only;
the calculators and audio generator do not control radio hardware, and no new
device API or host bridge is added. Article text and media are local; external
citations require a network to open.
`main/dipdesk.html` remains the canonical DipDesk packaging source only.
The app catalog and running-app panel can enter browser full screen and provide
an **Exit full screen** control; when the Fullscreen API is unavailable or
denied, a viewport-sized overlay provides the same exit control. **Open in new
tab** starts the app through the WebGUI shell with only its app ID in the URL,
so the sandboxed iframe and DipDesk host bridge remain in use rather than
exposing a direct SD resource URL.

Only the protected DipDesk app may use the host `postMessage` bridge. Its named
operations are `device.status`, `device.capabilities`, `h4.scan`, `h4.tune`,
`measurement.filter`, `measurement.chart`, `measurement.choke`,
`measurement.cable`, `measurement.coax`, `results.list`, `results.get`,
`results.compare`, `results.save`, `results.delete`, `calibration.status`, and
`calibration.action`. The host checks the active frame source, sandbox's
opaque `null` origin, request ID, exact message keys, and an operation-specific
argument schema. Scans require valid band/region/mode IDs and 2–201 points;
optional frequency bounds must be an increasing integer-Hz pair from 50 kHz
to 3 GHz. Tune uses the same frequency limits. Filter and chart measurements
require a valid range and 2–201 points (chart kind is fixed to `loss`);
coax accepts only `open` or `short`. Saved-result IDs are 1–65535 and compares
require two distinct IDs. Calibration actions are `begin`, `open`, `short`,
`load`, and `abort`; `begin` requires range 0–3.

The host makes calls with its own authenticated session; the app never receives
the token. It maps each operation to a fixed API route and provides no generic
URL proxy. Measurement actions require host approval; approval for scan, tune,
filter, chart, choke, or cable remains only until the app is closed. Each coax
measurement, saved-result save/delete, and calibration action prompts for host
approval individually. These operations remain subject to the NanoVNA-H4
capabilities and the same shared UART/DTAPI limits described above. The
`dipstick-app-v1` message contract and installation details are in
[`sdcard/companion/apps/README.md`](../../sdcard/companion/apps/README.md).

### Settings

The authenticated **Settings** panel groups four device areas:

- **Board info** reports the chip, firmware, uptime, reset reason, heap, PSRAM,
  and flash partitions. Its CPU bar represents clock frequency relative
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

### MCP server

Firmware with NanoVNA-H4 DipStick (`DTAPI/1`) support includes an optional MCP
Streamable HTTP endpoint at `http://<device-address>/mcp`. It is disabled by
default. In the authenticated WebGUI, open **Settings → MCP**, enable the
service, and generate a separate Bearer key. Settings reads report only
`key_configured`; they never return the secret. Generate or rotate the key to
reveal a new value once, then store it securely. Rotation immediately invalidates
the previous value. The key is independent from the WebGUI session token.

Configure the HTTP endpoint manually in an MCP client that permits custom
headers. The following is an illustrative client configuration; adapt its shape
to the client in use:

```json
{
  "mcpServers": {
    "dipstick": {
      "url": "http://192.168.4.1/mcp",
      "headers": {
        "Authorization": "Bearer <key-generated-in-Settings>"
      }
    }
  }
}
```

This static-key implementation does not provide OAuth 2.1 or OAuth discovery;
the client must send `Authorization: Bearer <key>` itself. Use `http://dipstick.local/mcp`
only on a network that supports mDNS. HTTP is not encrypted, and this project
does not enable NVS encryption, so use MCP only on a trusted local network.
Never paste a live key into source control, shared logs, screenshots, or an
untrusted client configuration.

The endpoint implements MCP protocol version `2025-11-25` with JSON-RPC
`initialize`, `ping`, `tools/list`, and `tools/call`. Send one JSON-RPC message
per `POST`, with `Content-Type: application/json` and an `Accept` header that
includes both `application/json` and `text/event-stream`. Include
`MCP-Protocol-Version: 2025-11-25` on requests after initialization. The server
returns JSON only, does not create persistent sessions or stream SSE, and
returns `405 Method Not Allowed` for authenticated `GET /mcp`. Notifications
receive `202 Accepted` with an empty body.

The WebGUI **Allowed browser Origins** field accepts one exact HTTP(S) origin
per line (for example `http://localhost:3000`), with no wildcard or path. A
browser request with a non-listed `Origin` is rejected with `403`; an empty list
rejects all browser Origins. Native clients that omit `Origin` may still
connect with the Bearer key. The key is required regardless of Origin. The
service serializes MCP and REST NanoVNA-H4 operations through the same operation lock.

`tools/list` is restricted to features reported by the connected NanoVNA-H4 firmware.
If the initial list contains only `get_device_capabilities`, call that tool and
then request `tools/list` again. Tool availability can also change when NanoVNA-H4
firmware/capabilities change. All schemas reject extra arguments and validate
values before issuing a NanoVNA-H4 operation:

| Tool | Input and behavior |
| --- | --- |
| `get_device_capabilities` | `{}`. Reads selected band/mode, calibration state, feature flags, advertised bands/regions/modes, and advanced action IDs. |
| `scan` | Required `band_id`, `region_id`, `mode_id` from the capability response; optional `points` 2–201 (default 201); optional paired `start_hz`/`stop_hz` integer frequencies from 50 kHz to 3 GHz inside the band's limits. Selects and measures; does not save. |
| `tune` | Required `frequency_hz`, integer Hz in 50 kHz–3 GHz. Performs a one-frequency measurement. |
| `calibration` | `action` is `status`, `begin`, `open`, `short`, `load`, or `abort`. `begin` requires `range` 0–3; every state-changing action requires `confirm:true`. Connect the OPEN, SHORT, or LOAD standard to PORT 1 when requested; calibration changes device state and calibration data. |
| `cable_check` | `{}`. Measures the connected cable and returns delay in ps, loss in dB, frequency in Hz, and the 12-point result. It does not save. |
| `coax_test` | `action` is `open` or `short`; keep the same cable and fixture for both measurements. Returns impedance, delay, and loss measurements; it does not save. |
| `saved_results` | `action` is `list`, `get`, `compare`, `save`, or `delete`; IDs are 1–65535. `get` needs `sequence`; `compare` needs two distinct IDs; `delete` needs `sequence`. `save` and `delete` require `confirm:true`; saving writes a current valid analysis to NanoVNA-H4 storage and deleting removes the selected stored result. |
| `get_h4_configuration` | `{}`. Reads supported NanoVNA-H4 configuration fields and their unsigned integer values. |
| `set_h4_configuration` | `field` is one of `theme`, `brightness`, `screen`, `jog`, `reference`, `region`, `generator`, `connection`, or `serial_speed`; `value` is an unsigned 32-bit integer; `confirm:true` is required. NanoVNA-H4 validates/persists the setting; the server reads it back to verify. |
| `run_advanced` | The `action` enum is built from actions advertised by NanoVNA-H4: chart actions `swr`, `smith`, `rx`, `loss`, plus `filter` and/or `choke` when supported. Chart actions and `filter` need `start_hz`, `stop_hz` (integer Hz, 50 kHz–3 GHz) and `points` (2–201); `choke` takes only `action`. Runs a validated measurement and returns NanoVNA-H4 text; it does not save. |

The MCP catalog intentionally has no unrestricted UART/terminal tool and no
STM32 reset, bootloader, or firmware-update tools. Invalid Origin, missing or
incorrect key, malformed requests, invalid tool arguments, missing NanoVNA-H4
capabilities, UART contention, and NanoVNA-H4 errors are rejected without executing an
unavailable operation. No OAuth login is implied by the Bearer header.

## REST API reference

### Authentication and endpoint list

Every authenticated feature route below requires the session Bearer token. The public login
route exchanges the username/password for a random token; `/api/v1/status`
remains public and reports whether default WebGUI credentials are still
active, including the default username.

At startup the ESP32 queries the NanoVNA-H4 over UART for its `DTAPI/1 CAPS` response
before starting the HTTP server. The authenticated capabilities endpoint uses
the latest successful response, and the WebGUI builds its selectors and feature
panels from the reported bands, modes, regions, and supported functions.

#### Endpoints

| Method and route | Purpose and body/query |
| --- | --- |
| `GET /api/v1/status` | Public ESP target/version and default-credential state (and its username). |
| `POST /api/v1/auth/login` | Public login: `{"username":"dipstick","password":"dipstick"}` returns a session Bearer token. |
| `POST /api/v1/auth/credentials` | Authenticated update: `{"username":"newname","password":"newpassword"}`; requires 1–32 allowed login characters and an 8–63 character printable-ASCII password. Returns a replacement session token. |
| `GET /api/v1/wifi/status` | Authenticated Wi-Fi state, saved SSID, DHCP IP and hostname; never returns a password. |
| `GET /api/v1/wifi/scan` | Authenticated scan of up to 20 visible networks, strongest duplicate SSID first; returns SSID, RSSI and security type only. Available while the setup AP is active; scan results are not saved. |
| `POST /api/v1/wifi/connect` | Authenticated router setup: `{"ssid":"Home Wi-Fi","password":"router-secret"}`. Saves credentials only after connection and mDNS succeed; returns the next URL and DHCP IP. An empty password is allowed for open networks. |
| `POST /api/v1/wifi/forget` | Authenticated removal: `{"confirm":true}` clears saved router credentials and returns to the setup AP after the response. |
| `POST /api/v1/uart/baud` | `{"baud":921600}` changes the ESP32 UART to one of `300`, `600`, `1200`, `2400`, `4800`, `9600`, `14400`, `19200`, `28800`, `38400`, `57600`, `76800`, `115200`, `230400`, `460800`, `500000`, `576000`, `921600`, `1000000`, `1152000`, `1500000`, `2000000`, `2500000`, or `3000000` baud. The default is 921600 when no rate is saved. WebGUI changes are saved across restarts. Direct API calls are temporary by default; `"persist":true` saves the selected rate across restarts. Configure the NanoVNA-H4 to match. |
| `GET /api/v1/serial/settings` | Returns serial console settings and the current UART baud setting for the Settings control. |
| `GET /api/v1/capabilities` | NanoVNA-H4 bands, modes, regions, current selection, calibration state, and supported RF features. |
| `GET /api/v1/sd/files?path=assets&offset=0` | Lists up to 100 entries from the NanoVNA-H4 SD directory; omit `path` for the root and use `next_offset` while `complete` is `false`. Requires NanoVNA-H4 firmware with the `DTAPI/1` file service and SD assets support. |
| `GET /api/v1/sd/file?path=assets%2Fconfig.ini` | Downloads a file from the NanoVNA-H4 SD card as `application/octet-stream`; file paths are limited to 126 bytes and downloads to 8 MiB. |
| `POST /api/v1/sd/file?path=assets%2Fconfig.ini&overwrite=false` | Uploads a raw `application/octet-stream` body to the NanoVNA-H4 SD card (maximum 8 MiB). Existing files return `409 Conflict` unless `overwrite=true`; path traversal and the root-level `DTAPhhhh.TMP` / `DTAPhhhh.BAK` staging names are rejected. |
| `DELETE /api/v1/sd/file?path=assets%2Fconfig.ini&confirm=true` | Deletes one file from the NanoVNA-H4 SD card. Requires explicit confirmation; directories cannot be deleted. |
| `POST /api/v1/sd/directory?path=assets%2Ffonts` | Creates one directory; its parent must already exist. Creating an existing directory succeeds without changing it. Requires authenticated WebGUI access and NanoVNA-H4 DTAPI `MKDIR` (`0x09`) support. |
| `GET /api/v1/apps` | Lists valid public apps for guests; a valid WebGUI Bearer token also includes protected apps. Requires the NanoVNA-H4 `DTAPI/1` file service and SD assets support. |
| `POST /api/v1/apps/access` | Authenticated JSON `{"appId":"rf-notes"}`; issues a 10-minute, read-only capability for one protected app. At most eight capabilities may be active. |
| `GET /api/v1/app-resources/<app-id>/<path>` | Reads a supported public app resource; a protected app requires the WebGUI Bearer token on this route. Read-only and confined to the app directory. |
| `GET /api/v1/app-access/<capability>/<app-id>/<path>` | Reads a protected app resource using the short-lived capability issued for that app; no WebGUI token is sent to the iframe. |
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
| `POST /api/v1/command` | Advanced raw shell endpoint; accepts `{"command":"version"}` and returns the NanoVNA-H4 text response. The command grammar is strictly allow-listed; quick read-only diagnostics have a 5-second transport timeout, while longer operations use the configured limit. |
| `POST /api/v1/stm32/bootloader` | `{"confirm":true}` selects STM32 system-memory boot mode by setting BOOT0 and pulsing NRST. Use the firmware endpoint below to transfer an image. |
| `POST /api/v1/stm32/reset` | `{"confirm":true}` resets the STM32 with BOOT0 low so the NanoVNA-H4 flash application starts. |
| `POST /api/v1/stm32/firmware` | Raw application `.bin` body (`application/octet-stream`) or a sparse `H4FW` segment envelope (`X-STM32-Image-Format: sparse-v1`), plus `X-Confirm-STM32-Update: true`. Authenticated; requires the BOOT0/NRST GPIO controls and a supported STM32F303 ROM bootloader. |
| `POST /api/v1/ota` | Raw ESP32 `.bin` image body; validates and reboots into the new image. |
| `GET /api/v1/mcp/settings` | WebGUI-session-authenticated MCP state, endpoint, exact allowed Origins, and a boolean `key_configured`; never returns the Bearer key. |
| `POST /api/v1/mcp/settings` | WebGUI-session-authenticated MCP settings: `{"enabled":false,"allowed_origins":"http://localhost:3000"}`; Origins are newline-separated exact values. |
| `POST /api/v1/mcp/key` | WebGUI-session-authenticated key generation/rotation; empty body, returns the new key once with `Cache-Control: no-store`. |

The server validates band IDs, region/mode IDs, frequencies, scan point
counts, action names, and result sequence IDs before building NanoVNA-H4 commands.
Errors use JSON and appropriate HTTP status codes (including `400` for invalid
input, `409` when there is no current analysis to save, and `504` for UART
timeouts). Raw `scan` is limited to output mask 7; the restricted `dtapi`
command family exposes the same typed operations for diagnostics.

#### SD card file API

SD file operations use the NanoVNA-H4's separate binary `dtapi file` session,
not the allow-listed text command endpoint. The DTAPI file protocol uses
CRC-checked COBS frames and stop-and-wait acknowledgements. Uploads are staged
and committed by the peer firmware; the ESP32 accepts only validated relative
paths and aborts interrupted sessions. This interface does not format the SD
card. A supported card and NanoVNA-H4 firmware built with the `DTAPI/1` file
service and SD assets support are required; the documented upstream build uses
`DTAPI=1 SD_ASSETS=1`. File deletion uses the DTAPI `DELETE` operation (`0x08`),
and directory creation uses `MKDIR` (`0x09`). Older STM32 peers without these
extensions retain list, download, and upload support but cannot provide the
corresponding operation. SD list, transfer, delete, and mkdir requests wait up
to 180 seconds for the shared H4 operation lock to become available; if it
remains busy, the route returns `503 Service Unavailable`.

The authenticated WebGUI displays a blocking, accessible busy dialog while it
lists directories or downloads, uploads, and deletes files. The dialog closes
while the user responds to overwrite or delete confirmation and resumes only
when a confirmed operation continues.

For command-line updates, `python tools/update_sdcard.py --base-url
http://192.168.4.1` uploads the repository's `sdcard/` tree through the same
authenticated API. The developer script defaults to the WebGUI credentials
`dipstick` / `dipstick`; set `DIPSTICK_PASSWORD` in the environment to use
another password. It sends files sequentially and uses `overwrite=true` for
each upload. Before uploading, it lists each destination directory, creates
missing directories from parent to child through `POST /api/v1/sd/directory`,
and lists them again to verify creation. This requires H4 peer firmware with
DTAPI `MKDIR` (`0x09`) support; the firmware source for that peer is maintained
outside this repository. Transient SD/H4 busy `503` responses are retried up to
twice, with 2- and 4-second delays. Use `--dry-run` to validate and list the
paths without contacting the device, or `--source-dir` and `--remote-dir` to
select a local subtree and its relative card destination. The script does not
delete remote-only files. Files remain subject to the 8 MiB size and 126-byte
path limits.

#### SD card web application API

`GET /api/v1/apps` scans `companion/apps/` and returns `{"apps":[...]}`. A
guest receives only entries with `requiresLogin: false`; an authorized request
also receives protected entries. Invalid manifests are omitted. `POST
/api/v1/apps/access` requires the WebGUI Bearer token and a JSON `appId` for a
valid protected app. It returns a random `capability` and `expiresIn: 600`;
after eight capabilities are active, new grants return `503` until a grant
expires.

`GET /api/v1/app-resources/<app-id>/<path>` serves an app file with its
allow-listed MIME type. Public resources need no token; protected resources on
this direct route require the WebGUI Bearer token. The iframe instead uses
`GET /api/v1/app-access/<capability>/<app-id>/<path>`, which checks the
capability and manifest for every request. The capability is read-only, scoped
to the issuing app, and expires after 10 minutes. Resource extensions are HTML,
HTM, CSS, JS, MJS, JSON, PNG, JPG, JPEG, GIF, SVG, WebP, and ICO; individual
resources are limited to 8 MiB and manifests to 4 KiB. The decoded full SD path
must fit the DTAPI 126-byte path limit; absolute paths, empty components,
traversal, and unsupported extensions are rejected.

App pages should use relative paths for local CSS, scripts, and assets so the
browser requests them under the same app route. They communicate with the host
using messages shaped like:

```json
{"channel":"dipstick-app-v1","type":"request","id":"req-1","operation":"device.status"}
```

Supported operations are `device.status` and `device.capabilities` with no
payload; `h4.tune` with `{"frequency_hz":14200000}`; and `h4.scan` with
`band_id`, `region_id`, `mode_id`, and `points` (2–201), plus an optional paired
`start_hz`/`stop_hz` range (50 kHz–3 GHz). Replies use the same channel and
request ID with `type: "response"`, `ok`, and either `result` or `error`. The
host accepts messages only from its active iframe's opaque `null` origin and
does not offer arbitrary REST or network requests to the app.

For example, fetch the guest catalog, issue a private app grant with the
WebGUI token, then request the app's entry using only the scoped capability:

```sh
curl --fail-with-body http://192.168.4.1/api/v1/apps

CAPABILITY=$(curl --fail-with-body --silent --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/json' \
  --data '{"appId":"rf-notes"}' \
  http://192.168.4.1/api/v1/apps/access | jq -r .capability)

curl --fail-with-body \
  "http://192.168.4.1/api/v1/app-access/${CAPABILITY}/rf-notes/index.html"
```

`GET /api/v1/sd/files` returns JSON with `entries` (`name`, `size`, and
`directory` for each entry), the requested `path` and `offset`, `next_offset`,
and `complete`. Each page contains at most 100 entries; omit `path` for the
root directory and request the returned `next_offset` while `complete` is
`false`. Paths are relative, URL-encoded in the query, and limited to 126
UTF-8 bytes. Absolute paths, traversal components, and invalid path separators
are rejected.

`GET /api/v1/sd/file` returns the selected file as
`application/octet-stream`. `POST /api/v1/sd/file` accepts a raw
`application/octet-stream` body up to 8 MiB. Without `overwrite=true`, an
existing file returns `409 Conflict`; a successful upload returns JSON with
`ok`, `bytes`, and `overwritten` and uses `201 Created` for a new file or
`200 OK` when replacing one. `DELETE /api/v1/sd/file` requires the `path` and
`confirm=true` query parameters and removes files only; a missing file returns
`404 Not Found`, a directory returns `409 Conflict`, and missing confirmation
or invalid paths return `400 Bad Request`. All four routes require the WebGUI
session Bearer token. The matching routes are listed in [Endpoints](#endpoints).

#### DipDesk DTAPI measurement contract

The three DipDesk endpoints use the authenticated, serialized NanoVNA-H4 operation
queue and allow up to 180 seconds for a measurement. The ESP32 validates every
response before returning JSON: sample counts and zero-based indices must match
the request, frequencies must be strictly increasing and remain in range, and
each response must terminate with `END` and no trailing data. The NanoVNA-H4 should
advertise `loss`, `filter`, and `choke` in its `DTAPI/1 CAPS` feature list.

The NanoVNA-H4 command and response records expected by the ESP32 are:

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
Malformed, truncated, out-of-order, or extra records are reported as a NanoVNA-H4
protocol error instead of being presented as measurement data.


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

#### SD card file examples

Use the session token from the login example above. List the root directory or
one relative folder; the returned `next_offset` can be used to fetch another
page when `complete` is `false`:

```sh
curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  'http://192.168.4.1/api/v1/sd/files'

curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  'http://192.168.4.1/api/v1/sd/files?path=assets&offset=0'
```

Download a file or upload a local file. URL-encode the relative path; add
`overwrite=true` only when intentionally replacing an existing file:

```sh
curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -o config.ini \
  'http://192.168.4.1/api/v1/sd/file?path=assets%2Fconfig.ini'

curl --fail-with-body --show-error \
  -H "Authorization: Bearer ${TOKEN}" \
  -H 'Content-Type: application/octet-stream' \
  --data-binary @config.ini \
  'http://192.168.4.1/api/v1/sd/file?path=assets%2Fconfig.ini'

curl --fail-with-body --show-error -X DELETE \
  -H "Authorization: Bearer ${TOKEN}" \
  'http://192.168.4.1/api/v1/sd/file?path=assets%2Fconfig.ini&confirm=true'
```

The upload above creates a new file; if that path already exists, the server
returns `409 Conflict`. To replace it, append `&overwrite=true` to the upload
URL after confirming that replacement is intended. The delete example also
requires explicit confirmation and cannot remove directories. These endpoints
do not provide SD-card formatting.

#### Local Python DTAPI emulator

The optional serial peer uses the repository's `sdcard/` directory by default,
so WebGUI file operations can be tested without an SD card or the STM32 peer.
From the project root, install `pyserial` and select the serial port and baud
rate connected to the ESP32 UART:

```sh
python -m pip install -r tools/dtapi_server/requirements.txt
python -m tools.dtapi_server --port /dev/ttyUSB0 --baud-rate 921600
```

The baud rate must match the ESP32 UART setting; `--root /path/to/sdcard` can
select another existing directory. The peer supports LIST, STAT, GET, PUT, and
DELETE, limits transfers to 8 MiB, and confines resolved paths (including
symlinks) to the selected root. DELETE removes files only. The ESP32 REST
endpoints remain authenticated; a real STM32 peer needs the matching DELETE
extension before WebGUI deletion can work with that firmware.

#### Local WebGUI test adapter

To run the embedded WebGUI against the Python DTAPI peer without an ESP32 or
serial hardware, start the POSIX loopback adapter from the project root:

```sh
python -m tools.dtapi_server.webgui_test --port 8765
```

Open `http://127.0.0.1:8765/` and use the local test login `dipstick` /
`dipstick`. The adapter serves `main/webgui.html`, mocks only the
status, settings, and capabilities responses needed to initialize the page, and
routes SD REST requests through a pseudo-terminal to the real Python DTAPI
peer. It binds only to loopback. It does not execute `main/web_server.c`,
emulate measurements, or replace a test on the ESP32 firmware.

The adapter defaults to the repository's `sdcard/` directory. Browse and
download it without mutation; use an isolated root for uploads, overwrites, or
deletes:

```sh
TEST_ROOT="$(mktemp -d)"
printf 'DTAPI test fixture\n' > "$TEST_ROOT/example.txt"
python -m tools.dtapi_server.webgui_test --port 8765 --root "$TEST_ROOT"
```

Use the WebGUI file panel to check listing, download, upload, overwrite
confirmation, and confirmed file deletion. Run the host-side integration tests
with `python -m unittest tools.test_dtapi_server tools.test_dtapi_webgui`; both
test modules use temporary storage and do not modify the repository's `sdcard/`.
The pseudo-terminal adapter requires a POSIX host such as Linux or macOS.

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

Use the same request body with `/api/v1/stm32/reset` to return the NanoVNA-H4 to its
flash application. Both requests reset the STM32 and interrupt measurements.

To upload a NanoVNA-H4 application image, use the WebGUI confirmation or send the raw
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
