# SD card applications

The Companion WebGUI reads the app IDs from `companion/apps/manifest.json` and each app's metadata from `companion/apps/<app-id>/manifest.json` on the NanoVNA-H4 SD card. Only listed apps with valid local package manifests are shown; unlisted folders, missing packages, and malformed app manifests are ignored. The `gitUrl` values in the central catalog are used for local refreshes only—the ESP32 never downloads apps from GitHub at runtime. It does not copy application files into firmware or mount its own SD card; it reads them through the NanoVNA-H4 `DTAPI/1` file service. The analyzer firmware must include SD assets support (the documented build uses `DTAPI=1 SD_ASSETS=1`).

Each application directory must contain a valid `manifest.json`, an HTML entry page, and the local styles, scripts, images, and other supported assets it needs. For example:

```text
companion/apps/rf-notes/
├── manifest.json
├── index.html
├── styles/
│   └── app.css
├── scripts/
│   └── app.js
└── images/
    └── thumbnail.png
```

Example manifest:

```json
{
  "format": "dipstick-app-v1",
  "name": "RF Notes",
  "version": "1.0.0",
  "gitUrl": "https://example.com/your-project",
  "thumbnail": "images/thumbnail.png",
  "description": "A short description shown in the Companion app menu.",
  "requiresLogin": false,
  "entry": "index.html"
}
```

`format`, `name`, `version`, `description`, `thumbnail`, `requiresLogin`, and `entry` are required. The manifest is limited to 4 KiB; `name` is limited to 80 UTF-8 bytes, `version` to 32 bytes, `description` to 256 bytes, and optional `gitUrl` to 256 bytes. `gitUrl` must be an HTTP(S) URL. `requiresLogin` must be a JSON boolean: public applications use `false` and appear before WebGUI login; protected applications use `true` and are listed only after login. An invalid or incomplete manifest is ignored.

The entry page and thumbnail paths are relative to the application directory. Paths must be relative and must not contain `.` or `..` path components; the complete path on the SD card, including `companion/apps/<app-id>/`, must fit the DTAPI 126-byte path limit. The entry must be an HTML file; the thumbnail must use a supported image format. Application resources are read-only and limited to 8 MiB per file. Supported resource extensions are HTML/HTM, CSS, JS/MJS, JSON, PNG, JPG/JPEG, GIF, SVG, WebP, and ICO. Use relative URLs for local CSS, scripts, and assets so they remain inside the application directory.

Applications run in an iframe sandboxed with `allow-scripts` only; they do not share the WebGUI origin or receive its session token. The read-only app resource routes return `Access-Control-Allow-Origin: *` so JavaScript in the sandbox's opaque `null` origin can fetch local resources; they do not accept WebGUI credentials, and protected resources still require a short-lived app-scoped capability. DipDesk uses the named `postMessage` operations `device.status`, `device.capabilities`, `h4.scan`, `h4.tune`, `measurement.filter`, `measurement.chart`, `measurement.choke`, `measurement.cable`, `measurement.coax`, `results.list`, `results.get`, `results.compare`, `results.save`, `results.delete`, `calibration.status`, and `calibration.action`. The host validates the frame source, opaque origin, message schema, and operation-specific arguments; it maps operations only to fixed device routes and does not provide a general REST proxy. Device-changing or measurement operations require host confirmation; permission for scan/tune/filter/chart/choke/cable remains until the app closes, while coax, saved-result changes, and each calibration step are confirmed individually. Protected app resources use a read-only capability scoped to one app and valid for 10 minutes; at most eight capabilities can be active, and the WebGUI session token remains in the host page.

This repository contains installable package snapshots for `wiki`, `electrical-kb`, `ham-kb`, and `dipdesk`. The central `manifest.json` in this directory uses the `dipstick-app-catalog-v1` format and lists app IDs and source `gitUrl` values for local refresh and WebGUI discovery. Each listed ID must match a supported package directory name, and its URL must be an HTTPS GitHub repository URL. The WebGUI reads metadata and login requirements from each listed app's local manifest. Each generated package also has its own `manifest.json` with the `dipstick-app-v1` metadata and source `gitUrl`.

From the Companion repository root, run `python -B tools/refresh_sd_apps.py` to fetch sources listed in the central catalog, validate them, and refresh those local package directories. This requires Git and network access; every listed package is prepared before any checked-in package is replaced, and a download or validation failure preserves the previous packages. A listed app is recreated if its local package directory is missing; app directories omitted from the catalog are left untouched. The command updates the Companion checkout only. Copy `manifest.json` and the listed generated app directories to matching paths under `companion/apps/` on the NanoVNA-H4 SD card to install them. The WebGUI shows listed apps with valid local manifests; the device does not download apps at runtime. `python -B tools/package_sd_apps.py` remains available to rebuild from the checked-in source snapshots without network access. Public apps are available before login; DipDesk is listed after login. The apps use the existing sandbox, read-only resource routes and restricted bridge documented below. HAM KB article text and media are local; its dated regulatory summaries are educational guidance, not legal advice.

See the [SD app and resource API documentation](../../../docs/github-wiki/WebGUI-and-REST-API.md#sd-card-web-applications) for endpoint details and the [Companion SD assets guide](../README.md) for the other resources on this card.

## Wiki package

The public **Wiki** app is maintained in the [Wiki source repository](https://github.com/RobertRupa/NanoVNA-DipStick-Wiki) and installed by copying the entire `sdcard/companion/apps/wiki/` directory to `companion/apps/wiki/` on the NanoVNA-H4 card. It includes source-cited hardware/revision cards with explicit experimental status, local original diagrams, and detailed DipStick installation/recovery, calibration, SD-storage, and Companion setup guides. Both full and firmware-fallback editions package one generic NanoVNA family photograph under CC BY-SA 4.0; its exact model/revision is not identified by the source, and the visible caption includes attribution and license. The full edition records source, license requirements, and resizing in its source registry; the firmware fallback has the matching registry under `docs/wiki-fallback/`. Article text and illustrations load locally; opening cited external sources requires a network connection. `/wiki/` remains the separate, shorter embedded firmware fallback.

## HAM KB package

The public **HAM KB** source is maintained in the [HAM KB repository](https://github.com/RobertRupa/NanoVNA-DipStick-HAM-KB). Refresh the package with `python -B tools/refresh_sd_apps.py`, then install or update it by copying the entire `sdcard/companion/apps/ham-kb/` directory to `companion/apps/ham-kb/` on the NanoVNA-H4 SD card and reopening or refreshing the WebGUI. The English offline articles include antenna comparisons and local calculators, AM/FM radio signal paths, communication protocols and decoding, a JavaScript Morse text/audio tool, and amateur-repeater operation. Figures and article text are packaged locally; external citations are links only.

The antenna and Morse tools run in the sandboxed app and do not call the device API or access radio hardware. Broadcast AM/FM, AirBand, and PMR446 examples explain receiver tuning only; regulatory guidance is educational, date-qualified, and not authorization to transmit. Check current requirements with the relevant official authority and use only equipment/service configurations permitted in your jurisdiction.
