---
name: esp-idf-build
description: Build and verify NanoVNA DipStick Companion firmware for ESP32-C3, C5, C6, or S3 with the correct target-specific flash and partition profile.
---

# ESP-IDF build

Use this skill when configuring, compiling, or checking firmware build artifacts for this repository.

Keep all documentation and project files created or edited for this repository in English, including comments, user-facing text, and generated release notes.

## Project facts

- Supported XIAO targets are `esp32c3`, `esp32c5`, `esp32c6`, and `esp32s3`.
- C3/C6 use 4 MiB flash and `partitions.csv` with two `0x1E0000` OTA slots. C5/S3 use 8 MiB flash and `partitions_8mb.csv` with two `0x3E0000` OTA slots.
- The README and `.github/workflows/release.yml` use ESP-IDF 6.1.1, and all four supported targets have been verified with that version. Follow the version required by the task and report any intentional mismatch rather than silently changing either source.
- `idf.py build` runs the H4 theme synchronization from `main/CMakeLists.txt`; it fetches upstream when reachable and uses `tools/h4_themes_fallback.json` if the network is unavailable. Invalid upstream data or an invalid local snapshot must still fail visibly.
- When adding a board, follow the README's **Add a new ESP32 board target** checklist. In particular, keep the target profile, verified GPIO defaults, release matrix and factory-image package list, web flasher manifest, and this supported-target summary in sync.

## Workflow

1. Read the README build section, target defaults, `main/Kconfig.projbuild`, the partition CSV for the target, and the relevant release workflow before choosing a build configuration.
2. Check that the ESP-IDF environment is activated (`idf.py --version`, `python --version`) and record the selected target and IDF version.
3. Before selecting a target, clear any inherited target override (`unset IDF_TARGET`). Keep each target in its own build directory and sdkconfig; do not reuse the repository-root `sdkconfig` across targets. For example:

   ```sh
   TARGET=esp32c5
   BUILD_DIR=build-agent-esp32c5
   idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" set-target "$TARGET"
   idf.py -B "$BUILD_DIR" -D "SDKCONFIG=$BUILD_DIR/sdkconfig" build
   ```

   Substitute the requested target and use a distinct build directory for each variant.

4. After the build, verify the generated `sdkconfig` target, flash size, and partition filename. Parse `partition_table/partition-table.bin` with `$IDF_PATH/components/partition_table/gen_esp32part.py`; confirm the OTA slot size matches the target profile.
5. Check `nanovna_dipstick_companion.bin` exists and fits in one OTA slot. Report the exact build directory, IDF version, target, app size, partition sizes, and any build warnings or failures.

## Release assets

- Build the complete local release bundle from the repository root with ESP-IDF 6.1.1 activated: `bash tools/firmware_release.sh`. It uses separate `build-release-<target>` directories, checks each configured target, and writes the validated bundle to `release-assets/<current-tag-or-branch>/`.
- A complete release has exactly these six required downloadable assets: `dipstick-xiao-esp32c3-factory.bin`, `dipstick-xiao-esp32c5-factory.bin`, `dipstick-xiao-esp32c6-factory.bin`, `dipstick-xiao-esp32s3-factory.bin`, `nanovna-dipstick-webflasher-<tag>.zip`, and `nanovna-dipstick-sdcard-<tag>.zip`. Each `.bin` is a merged factory image; it is not the raw app image for OTA.
- The standalone web flasher ZIP must contain the site files, its `assets/`, all four matching factory images in `webflasher/firmware/`, and a manifest whose four chip families and relative firmware paths resolve inside the ZIP. Do not upload a source-only release or a ZIP that merely references remote/latest firmware.
- The SD-card ZIP contains the files from `sdcard/` under paths relative to that directory, without an extra `sdcard/` parent directory; validate its contents and extract it directly into the NanoVNA-H4 SD-card root.
- `.github/workflows/release.yml` calls the same release script and uploads the six named files directly to the GitHub Release; do not reintroduce intermediate Actions artifacts for firmware packaging. The Pages deployment is separate and does not replace the downloadable ZIPs.
- Before reporting a release complete, inspect its GitHub Release assets and verify all four factory image names plus both tag-matched ZIPs are present. If CI built a validated local bundle but publication failed, retry the upload with those exact six files (using overwrite/clobber for an existing same-name asset), then inspect the release again. Never report success based only on a successful build or a green packaging step.

## Troubleshooting notes

- An activated ESP-IDF shell can retain `IDF_TARGET` from an earlier build. This may make `set-target` or a later build use an unexpected chip even when `-B` and the directory name look correct. Run `unset IDF_TARGET` before configuring a target, then verify both `CONFIG_IDF_TARGET` in that build's `sdkconfig` and `IDF_TARGET` in `CMakeCache.txt` before trusting the output.
- A build directory named for one target is not evidence that it contains that target. If the cache, sdkconfig, and requested target disagree, do not report the build as verified; configure a separate corrected build directory and rebuild.
- If ESP32-S3 configuration says `xtensa-esp32s3-elf-gcc` is missing, first inspect the installed toolchain list and search the ESP-IDF tool installation for the compiler. Some ESP-IDF installations place the S3 compiler under an `xtensa-esp-elf/.../xtensa-esp-elf/bin` directory rather than a directory named `xtensa-esp32s3-elf`; add the actual matching `bin` directory to `PATH` only after confirming the executable exists.
- ESP-IDF may update `dependencies.lock` during configuration/build. `tools/firmware_release.sh` restores only the target metadata it changed for its multi-target loop and reports that restoration; if any other lockfile content changes, the script leaves it for review and fails rather than reverting it silently.

## Safety

- Do not flash from this skill unless the user separately requested a flash operation.
- Do not assume an existing build directory is correctly configured from its name; inspect its `sdkconfig` and `flash_args` first. In particular, do not use an old 4 MiB C5 build for an 8 MiB board.
- Prefer a new isolated build directory over deleting or cleaning an existing build. Only run `idf.py fullclean` after confirming the selected build directory is disposable.
- Do not suppress invalid theme data or proceed using stale generated theme data; the checked-in snapshot is the explicit fallback for network errors only.