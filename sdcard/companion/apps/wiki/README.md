# Wiki SD application

This is the public, installable **Wiki** app for the NanoVNA-H4 SD card. Its
generated `manifest.json` uses app ID `wiki` and `requiresLogin: false`, so the
WebGUI lists it before login. From the project root, generate the package with
`python -B tools/package_sd_apps.py`, then copy the entire
`sdcard/companion/apps/wiki/` directory to `companion/apps/wiki/` on the H4
card. Do not copy only `index.html`; local articles, scripts, styles, thumbnail,
and diagrams must stay together.

The full app is generated from [`docs/wiki/`](../../../../docs/wiki/). Its
articles and original diagrams are local, along with a generic NanoVNA family
photo licensed under CC BY-SA 4.0. The photo's exact model/revision is not
identified by its source; its caption provides the credit and license, and
`assets/media/attributions.json` records its source and resizing. Cited external
references need a network connection. The firmware-hosted `/wiki/` route
remains a separate, shorter embedded fallback with the same topic and section
IDs. Serving SD applications requires NanoVNA-H4 firmware with
`DTAPI=1 SD_ASSETS=1`.

## H4 DTAPI development build

Build the H4 image with the ESP32 API, SD assets, overclocked SD SPI and no
built-in starter calibrations:

```sh
make TARGET=F303 DTAPI=1 SD_ASSETS=1 SD_SPI_OVERCLOCK=1 DT_STARTERS=0
```

The output is the two-part `build/H4.dfu` image. Enter USB DFU mode before
flashing (`reset dfu` over the USB serial connection or Settings → Firmware
update pressed twice), then run:

```sh
make TARGET=F303 DTAPI=1 SD_ASSETS=1 SD_SPI_OVERCLOCK=1 DT_STARTERS=0 flash
```

Since `DT_STARTERS=0` omits built-in starter calibrations, copy `STARTERS.DAT`
to `DIPSTICK/DATA/` on the card or calibrate ranges manually. The 36 MHz SD SPI
setting is experimental and may not work with every card or board.

## Companion link status

The ESP32 companion must send `dtapi status` at least every 30 seconds, including
while idle. If the H4 receives no update for 30 seconds, it shows the red crossed
Wi-Fi/link-failure icon; a fresh status restores the reported Wi-Fi state.

## Documentation sources

- [Project README](../../../../README.md#sd-card-files-on-the-h4) — SD assets,
  calibration files and the combined development build.
- [DTAPI reference](../../../../docs/DTAPI.md) — status command, protocol and
  SD file-transfer details.