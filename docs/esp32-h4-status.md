# ESP32-to-NanoVNA-H4 status command

The Companion ESP32 reports selected device state to the NanoVNA-H4 over the
same UART used for the NanoVNA-H4 console. This page documents the command
emitted by the ESP32 sender; the NanoVNA-H4 must run a firmware build that
includes the matching DTAPI status receiver.

## Wire format

The ESP32 sends one ASCII command line, terminated by a carriage return
(`CR`, `\r`):

```text
dtapi status <wifi-mode> <rssi-percent> <idle|busy> <source>\r
```

Example for an 80% signal bucket and a WebGUI command in progress:

```text
dtapi status AP+STA 80 busy webgui\r
```

| Field | Meaning and current values |
| --- | --- |
| `wifi-mode` | Current ESP32 Wi-Fi mode: `OFF`, `STA`, `AP`, `AP+STA`, or `unknown`. |
| `rssi-percent` | Quantized station RSSI in 20-point increments. When the station is disconnected, this is `0`. |
| `idle|busy` | `busy` while a WebGUI, TCP, or USB request is using the NanoVNA-H4 UART; otherwise `idle`. The status report itself is not counted as user serial activity. |
| `source` | `webgui`, `tcp`, or `usb` while busy; `none` while idle. |

The RSSI bucket boundaries are:

| RSSI | Reported value |
| --- | ---: |
| `-50 dBm` or stronger | `100` |
| `-60` through `-51 dBm` | `80` |
| `-70` through `-61 dBm` | `60` |
| `-80` through `-71 dBm` | `40` |
| `-90` through `-81 dBm` | `20` |
| Weaker than `-90 dBm` | `0` |

## Reporting behavior and compatibility

The ESP32 samples Wi-Fi status about once per second and observes UART activity
through the serial bridge. It coalesces changes and sends when a reported value
differs from the last successful report and the UART has been idle for at least
15 seconds. The same 15-second minimum interval applies after the previous
status report, so frequent state changes produce one latest-state report after
the quiet period instead of a burst. If the state is unchanged, a refresh report
is sent 25 seconds after the last successful report, provided the UART has been
idle for at least 15 seconds; recent UART activity postpones either kind of
report. The first report is sent after the initial 15 seconds of quiet. Failed
sends are retried after about five seconds, subject to the same quiet-period
checks. The serialized UART worker checks the idle period again immediately
before sending, preventing a queued command from being followed by a status
report too soon.

The ESP32 firmware in this repository implements only the sender. Use
NanoVNA-H4 firmware whose DTAPI includes the `dtapi status` receiver; the
receiver accepts the Wi-Fi mode, quantized RSSI, serial state, and source, and
silently accepts a valid update. No SSID, Bluetooth state, or WebGUI IP is sent
by this command. A malformed status command is reported by DTAPI as `ERR ARG`.