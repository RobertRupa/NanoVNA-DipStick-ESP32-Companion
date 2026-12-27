# DipDesk SD application

DipDesk is distributed as a protected SD card application generated from the
canonical `main/dipdesk.html` source. The generated `index.html` is packaged
with an app manifest and thumbnail by running:

```sh
python -B tools/package_sd_apps.py
```

The manifest sets `requiresLogin` to `true`, so the WebGUI lists DipDesk only
after sign-in. It runs in an isolated `iframe` sandbox; the WebGUI keeps the
session token and mediates the named measurement, saved-result, and calibration
operations through its validated host bridge. The app does not receive the
token or a general-purpose API proxy.

`main/dipdesk.html` is the canonical packaging source and is not embedded or
served at `/dipdesk`; the SD application is the only DipDesk page provided by
the Companion. Install this package on the NanoVNA-H4 SD card and regenerate it
after changing the source so the distributed copy stays in sync.