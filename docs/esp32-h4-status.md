# ESP32-to-NanoVNA-H4 status command

The Companion ESP32 reports selected device state to the NanoVNA-H4 over the
same UART used for the NanoVNA-H4 console. This page documents the command emitted by
the ESP32 sender; it does not imply that the current NanoVNA-H4 firmware parses or
displays the report.

## Wire format

The ESP32 sends one ASCII command line, terminated by a carriage return
(`CR`, `\r`):

```text
dtapi status connected <wifi-mode> <ssid-hex> <rssi-percent> <bt-status> <bt-state> <serial-state> <serial-source> <webgui-ip>\r
```

Example for SSID `Field Test`, an 80% signal bucket, and a WebGUI command in
progress:

```text
dtapi status connected AP+STA 4669656c642054657374 80 disabled not_initialized busy webgui 192.168.4.1\r
```

`connected` is a fixed protocol token. It is not a statement that the Wi-Fi
station is associated; use the Wi-Fi mode, SSID, and signal fields for that.

| Field | Meaning and current values |
| --- | --- |
| `wifi-mode` | Current ESP32 Wi-Fi mode: `OFF`, `STA`, `AP`, `AP+STA`, or `unknown`. |
| `ssid-hex` | Connected router SSID bytes, encoded as lowercase hexadecimal so spaces do not split the command. `-` means no connected station SSID is available. |
| `rssi-percent` | Quantized station RSSI in 20-point increments. When the station is disconnected, this is `0`. |
| `bt-status` | Currently always `disabled`. |
| `bt-state` | Currently always `not_initialized`; the Companion does not initialize Bluetooth. |
| `serial-state` | `busy` while a WebGUI, TCP, or USB request is being processed on the NanoVNA-H4 UART; otherwise `idle`. The status report itself is not counted as user serial activity. |
| `serial-source` | `webgui`, `tcp`, or `usb` while busy; `none` while idle. |
| `webgui-ip` | The current WebGUI address, or `-` if no address is available. The router address is preferred while connected; otherwise the active setup AP address is used. |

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

The ESP32 sends a report after startup, then only when one or more reported
values change. Wi-Fi status is sampled about once per second; UART busy/idle
changes are observed through the serial bridge. A failed send is retried after
about five seconds. The command is submitted through the serialized UART worker,
so it does not write to the NanoVNA-H4 UART concurrently with other commands.

The ESP32 firmware in this repository implements only the sender. The NanoVNA-H4
firmware must add a `dtapi status` receiver to accept and display these fields;
without that receiver the status is not shown on the analyzer. The SSID is
encoded, not encrypted, so treat this telemetry as visible to any device that
can monitor the UART.