# Build and release

## Release builds

Pushing a stable `vMAJOR.MINOR.PATCH` tag, or changing the explicit `release-version.txt` release request on `main`, starts the GitHub Actions release workflow. Choose a new version that has not been published; the workflow refuses to retarget an existing tag. For a version-file request, it builds the exact triggering commit with the requested local tag, then creates the remote release only after the validated build. Ordinary source changes on `main` do not publish firmware. It runs
`tools/firmware_release.sh` with ESP-IDF 6.1.1, attaches four merged factory
images (XIAO ESP32-C3, C5, C6, and S3), a standalone web flasher ZIP, and a ZIP
of the `sdcard/` contents to the GitHub release. The separate WebFlasher workflow
then deploys to [GitHub Pages](https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/).
The factory images include the bootloader, partition table, and application;
they are for USB installation or recovery, not OTA. OTA requires the matching
raw application image. The self-hosted Actions runner must be version 2.327.1
or newer for the Node.js 24-based actions used by this workflow.

Manually dispatching the workflow builds and validates the local release bundle
for the selected ref, but does not create a GitHub release, retain an Actions
artifact, or deploy GitHub Pages.

### Build and publish a release manually

Check out the exact release commit and create the local `v*` tag there if it
does not already exist and point to that commit. The script uses the tag for the
ZIP filename and manifest version. Activate ESP-IDF 6.1.1, then build the
complete bundle from the repository root:

```sh
TAG=vX.Y.Z
RELEASE_COMMIT=main # replace with the exact commit to release
git switch --detach "$RELEASE_COMMIT"
git tag "$TAG" # omit if this local tag already points to this commit
# Activate ESP-IDF 6.1.1 in this shell before continuing.
bash tools/firmware_release.sh
```

The script uses isolated `build-release-<target>` directories, verifies each
target configuration, and writes the four factory images,
`nanovna-dipstick-webflasher-<tag>.zip`, and
`nanovna-dipstick-sdcard-<tag>.zip` to `release-assets/<tag>/` (or to an
optional output directory passed as its first argument). It validates the ZIPs,
manifest paths, image contents, and hashes before publishing the local files.
The complete set is:

- `dipstick-xiao-esp32c3-factory.bin`
- `dipstick-xiao-esp32c5-factory.bin`
- `dipstick-xiao-esp32c6-factory.bin`
- `dipstick-xiao-esp32s3-factory.bin`
- `nanovna-dipstick-webflasher-<tag>.zip`
- `nanovna-dipstick-sdcard-<tag>.zip`

The SD-card ZIP contains files under paths relative to `sdcard/`, with no extra
parent directory; extract it directly into the root of the NanoVNA-H4 SD card.

### Refresh SD application packages

The checked-in SD app folders are package snapshots; they are not fetched by the
device at runtime. Their canonical sources are maintained separately in the
[Wiki](https://github.com/RobertRupa/NanoVNA-DipStick-Wiki),
[Electrical KB](https://github.com/RobertRupa/NanoVNA-DipStick-Electrical-KB),
[HAM KB](https://github.com/RobertRupa/NanoVNA-DipStick-HAM-KB), and
[SD-DipDesk](https://github.com/RobertRupa/NanoVNA-DipStick-SD-DipDesk)
repositories. The DipDesk SD app has its own source repository; the desktop
upstream `https://github.com/myqrplife/DipDesk` is separate and unchanged.

Before building an SD-card release that should contain the latest app sources,
run this command from the Companion repository root:

```sh
python -B tools/refresh_sd_apps.py
```

The refresh command reads the app IDs and `gitUrl` values from the central
`sdcard/companion/apps/manifest.json` catalog, clones those GitHub repositories,
validates required files and app structure, then stages every listed package
before replacing the checked-in snapshots. It can recreate a listed package if
its local directory is missing; apps omitted from the catalog are left alone.
It requires Git and network access; download or validation errors leave the
existing packages intact. It updates the Companion checkout only and does not
install files on an SD card. Copy the central catalog and package directories
to the card to install them; the WebGUI then shows only listed apps with valid
local package manifests. The device reads app files from the card and never
fetches GitHub sources at runtime. The subsequent release build packages the
snapshots currently present in `sdcard/`.

To create a GitHub release and upload all six assets with GitHub CLI, use an
English release note and run:

```sh
TAG=vX.Y.Z
RELEASE_DIR="release-assets/$TAG"
gh release create "$TAG" \
  --target "$(git rev-parse "$TAG")" \
  --title "NanoVNA DipStick Companion $TAG" \
  --notes "Includes four XIAO factory firmware images, a standalone web flasher, and the NanoVNA-H4 SD-card files. Extract the SD-card ZIP into the card root. Factory images are for USB installation or recovery; OTA requires the matching raw application image." \
  "$RELEASE_DIR/dipstick-xiao-esp32c3-factory.bin" \
  "$RELEASE_DIR/dipstick-xiao-esp32c5-factory.bin" \
  "$RELEASE_DIR/dipstick-xiao-esp32c6-factory.bin" \
  "$RELEASE_DIR/dipstick-xiao-esp32s3-factory.bin" \
  "$RELEASE_DIR/nanovna-dipstick-webflasher-$TAG.zip" \
  "$RELEASE_DIR/nanovna-dipstick-sdcard-$TAG.zip"
```

If the GitHub release already exists, upload or replace the same six files
with:

```sh
TAG=vX.Y.Z
RELEASE_DIR="release-assets/$TAG"
gh release upload "$TAG" \
  "$RELEASE_DIR/dipstick-xiao-esp32c3-factory.bin" \
  "$RELEASE_DIR/dipstick-xiao-esp32c5-factory.bin" \
  "$RELEASE_DIR/dipstick-xiao-esp32c6-factory.bin" \
  "$RELEASE_DIR/dipstick-xiao-esp32s3-factory.bin" \
  "$RELEASE_DIR/nanovna-dipstick-webflasher-$TAG.zip" \
  "$RELEASE_DIR/nanovna-dipstick-sdcard-$TAG.zip" \
  --clobber
```

Verify the published release with `gh release view "$TAG"` and confirm all
six assets are present; a successful local build alone does not mean
publication succeeded. A manually created release does not trigger the
tag-push firmware build. Published releases, successful tag release builds, changes to WebFlasher files on main, and manual WebFlasher workflow dispatches update the Pages site. The deployment downloads and verifies published factory images, then generates same-origin manifests and a version catalog with the WebFlasher build commit and timestamp.

The ESP-IDF 6.1.1 application builds for ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3. A
separate NanoVNA-H4 firmware build enables its USART1 shell as the UART
coprocessor link; it must include the changes in
[PR #443](https://github.com/HamRadioDude/NanoVNA-DipStick/pull/443).

## Configure and build

Use ESP-IDF 6.1.1 and a module with at least 4 MB flash. The C5 and S3 targets
select the 8 MB flash profile; C3 and C6 use the 4 MB profile. From this directory,
select one target, configure credentials and pins, then build:

```sh
idf.py set-target esp32c3
idf.py menuconfig
idf.py build
```

The build downloads the latest NanoVNA-H4 LCD theme palette from the original
[NanoVNA-DipStick repository](https://github.com/HamRadioDude/NanoVNA-DipStick)
and uses it for the WebGUI theme selector and colors. If upstream cannot be
reached, it uses the checked-in snapshot in `tools/h4_themes_fallback.json` so
the build can continue offline; malformed upstream data still stops the build.
The snapshot may lag behind upstream until it is refreshed. NanoVNA-H4 screens are
drawn by firmware code rather than separate per-theme image assets.

Repeat with `esp32c5`, `esp32c6`, or `esp32s3` to build those variants. These are
the ESP-IDF chip targets used by the four XIAO board variants. Fresh
configurations combine `sdkconfig.defaults` with any `sdkconfig.defaults.<target>`
profile and the target-specific pin defaults in
`main/Kconfig.projbuild`. The default WebGUI username and password are both
`dipstick`; the WebGUI offers an optional prompt to change the default login
after the first login. The Wi-Fi setup access point password also defaults to
`dipstick` and is a separate setting. An old configuration with an empty AP
password also falls back to `dipstick`. Change the AP password separately in
**NanoVNA DipStick Companion** if you want to secure the AP with a non-default
key. The XIAO defaults are:

| Board / IDF target | UART RX (NanoVNA-H4 TX) | UART TX (NanoVNA-H4 RX) | STM32 BOOT0 | STM32 NRST GPIO |
| --- | --- | --- | --- | --- |
| XIAO ESP32-C3 / `esp32c3` | D2 / GPIO4 | D3 / GPIO5 | D1 / GPIO3 | D10 / GPIO10 |
| XIAO ESP32-C5 / `esp32c5` | D9 / GPIO9 | D10 / GPIO10 | D4 / GPIO23 | D5 / GPIO24 |
| XIAO ESP32-C6 / `esp32c6` | D9 / GPIO20 | D10 / GPIO18 | D4 / GPIO22 | D5 / GPIO23 |
| XIAO ESP32-S3 / `esp32s3` | D9 / GPIO8 | D10 / GPIO9 | D4 / GPIO5 | D5 / GPIO6 |

The S3 uses the same XIAO pad labels as the C5; its chip GPIO numbers differ.
The S3 pin mapping follows [Seeed's XIAO ESP32-S3 pin map](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/).

The UART pins leave the boards' D6/D7 UART0 pins free. On the C3, D2/D3 also
have JTAG alternate functions; using them for UART means those pins are not
available for external JTAG. Other ESP32 boards use generic defaults and have
STM32 control disabled; set their GPIOs in menuconfig only after checking the
board pinout and whether the direct wiring described below is appropriate.
During ESP32 initialization, the configured control GPIOs are set for normal
operation: BOOT0 is low and NRST is released. The firmware changes these lines
when an STM32 reset or boot-mode action is requested.

The C3/C6 partition table reserves two 1.875 MiB OTA slots for 4 MB flash
modules. C5/S3 use a separate 8 MB profile with two 3.875 MiB OTA slots. The
generated firmware is `build/nanovna_dipstick_companion.bin`.

## Docker build and test environment

The repository `Dockerfile` uses the official `espressif/idf:v6.1.1` image,
matching the ESP-IDF version in the release workflow. The Docker image contains
the toolchain, not a copy of the project; mount the checkout at `/project` for
each command. `.dockerignore` keeps the Docker build context limited to the
Dockerfile.

Build the local toolchain image and run the Python test suite:

```sh
docker build -t nanovna-companion-builder:esp-idf-6.1.1 .
docker run --rm -v "$PWD:/project" -w /project nanovna-companion-builder:esp-idf-6.1.1 \
  python -B -m unittest discover -s tools -p 'test_*.py'
```

Use a separate build directory and `sdkconfig` for each target. For example,
this builds ESP32-C6 without changing the root `sdkconfig`:

```sh
docker run --rm -v "$PWD:/project" -w /project -e IDF_GIT_SAFE_DIR=/project \
  nanovna-companion-builder:esp-idf-6.1.1 bash -c '
    set -e
    TARGET=esp32c6
    BUILD_DIR="build-docker-${TARGET}"
    idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" set-target "$TARGET"
    idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" build
  '
```

Replace `esp32c6` with `esp32c3`, `esp32c5`, or `esp32s3` to build another
supported board. The resulting application binary is under that target's
`build-docker-<target>/` directory. The bind mount makes build outputs visible
on the host. On Linux, the default container user may create root-owned output
files; use an appropriately configured Docker user if host ownership matters.

To build the complete local release bundle for all four targets, including the
merged factory images, web flasher ZIP, and SD-card contents ZIP, run the
existing release script:

```sh
docker run --rm -v "$PWD:/project" -w /project -e IDF_GIT_SAFE_DIR=/project \
  nanovna-companion-builder:esp-idf-6.1.1 \
  bash tools/firmware_release.sh release-assets/<release-id>
```

This command requires a Git checkout and writes release assets under the
mounted directory. It validates the bundle but does not publish a GitHub
release or deploy the web flasher. The default container user can leave
root-owned files in `release-assets/` on Linux; consider a dedicated worktree
or Docker user configuration if that is undesirable.

The scheduled **Check ESP-IDF component updates** workflow runs
`idf.py update-dependencies` against the component registry and compares the
resolved versions with `dependencies.lock`. It runs weekly and on demand; if a
new compatible component version is available, the workflow fails and shows
the proposed lockfile changes without committing them.

## Add a new ESP32 board target

Use this checklist when bringing up another ESP32 board. The ESP-IDF target is
the chip family (for example, `esp32c6`), not necessarily the board's product
name. Confirm the exact chip and board revision, and make sure the ESP-IDF
version used by local builds and CI supports that target.

1. **Verify the hardware.** Record the board's flash capacity, PSRAM presence,
   PSRAM bus mode and speed, USB/serial behavior, and the manufacturer pinout.
   Identify GPIOs for NanoVNA-H4 UART TX/RX and optional STM32 BOOT0/NRST control; check
   voltage levels, boot-strapping pins, and conflicts with USB or other board
   functions. Do not infer GPIO numbers from another board that uses the same
   XIAO pad labels.
2. **Configure the target.** The shared `sdkconfig.defaults` is used by every
   target. Add `sdkconfig.defaults.<target>` only for settings that differ,
   such as flash size, partition-table filename, or supported PSRAM mode and
   speed. Select or add a partition CSV that matches the actual flash layout
   and leaves valid OTA slots; do not assume the existing 4 MiB and 8 MiB
   layouts fit a different capacity. In `main/Kconfig.projbuild`, add
   target-specific UART and optional STM32-control GPIO defaults only after
   verifying the board pinout. Keep generic control defaults disabled for
   unverified boards, and adjust GPIO ranges if the chip requires it.
3. **Check firmware compatibility.** Review target-specific code and
   dependencies for supported peripherals, memory/PSRAM assumptions, USB
   console behavior, and GPIO capabilities. Update capability reporting or
   feature guards if a feature is unavailable on the new chip.
4. **Build in an isolated directory.** Activate the intended ESP-IDF version,
   clear an inherited `IDF_TARGET`, and use a separate build directory and
   `sdkconfig` for the target:

   ```sh
   TARGET=esp32xx
   BUILD_DIR="build-verify-${TARGET}"
   unset IDF_TARGET
   idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" set-target "$TARGET"
   idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" build
   ```

   Verify the generated `sdkconfig` and `CMakeCache.txt` identify the requested
   target, flash size, and partition profile. Parse the generated partition
   table and confirm both OTA slots and the application image fit. The build
   also synchronizes the NanoVNA-H4 theme, using the checked-in fallback snapshot if
   upstream is unreachable. Test serial, WebGUI/API, and boot behavior on the
   actual board before marking its wiring or features as supported; do not
   flash it unless installation was explicitly requested.
5. **Integrate and document it.** Update the board specifications and pin map
   in this README, plus any relevant wiring or flashing instructions. Add the
   target to both the build matrix and the explicit factory-image package list
   in `.github/workflows/release.yml`; update `webflasher/manifest.json` and
   the board descriptions/wiring in `webflasher/index.html`. Review
   `tools/esp32/` helpers and extend their target checks only if their reset or
   flashing procedure is valid for this board. Keep the supported-target list
   and profile summary in `.junie/skills/esp-idf-build/SKILL.md` in sync.

## ESP-IDF 6.1.1 build diagnostics

Clean builds for ESP32-C3, ESP32-C5, ESP32-C6, and ESP32-S3 succeed. The
remaining notices originate in ESP-IDF under `$IDF_PATH/components`: Kconfig
hex-literal deprecations and Bluedroid choice-symbol warnings; CMake also warns
about private include dependencies between `esp_wifi` and `wpa_supplicant`.

These are upstream diagnostics; the project does not patch ESP-IDF or suppress them globally.
