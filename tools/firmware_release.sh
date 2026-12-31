#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s [OUTPUT_DIR]\n' "$0"
  printf 'Build factory images and package all release assets for supported XIAO targets.\n'
  printf 'The default output directory is release-assets/<current-tag-or-branch>.\n'
}

if [[ ${1:-} == "--help" || ${1:-} == "-h" ]]; then
  usage
  exit 0
fi

if [[ $# -gt 1 ]]; then
  usage >&2
  exit 2
fi

repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd "$repo_dir"

for command_name in git idf.py python python3 sha256sum; do
  if ! command -v "$command_name" >/dev/null 2>&1; then
    printf 'Required command not found: %s\n' "$command_name" >&2
    if [[ $command_name == idf.py || $command_name == python ]]; then
      printf 'Activate the ESP-IDF environment before running this script.\n' >&2
    fi
    exit 2
  fi
done

idf_version=$(idf.py --version)
if [[ $idf_version != 'ESP-IDF v6.1.1' ]]; then
  printf 'Release builds require ESP-IDF v6.1.1; found: %s\n' "$idf_version" >&2
  exit 2
fi

release_ref=$(git describe --tags --exact-match HEAD 2>/dev/null || git branch --show-current)
if [[ -z "$release_ref" ]]; then
  release_ref=$(git rev-parse --short HEAD)
fi
release_id=${release_ref//\//-}

if [[ $# -eq 1 ]]; then
  output_dir=$1
  if [[ $output_dir != /* ]]; then
    output_dir="$repo_dir/$output_dir"
  fi
else
  output_dir="$repo_dir/release-assets/$release_id"
fi
mkdir -p -- "$output_dir"
stage_dir=$(mktemp -d "$output_dir/.release.XXXXXX")
lockfile="$repo_dir/dependencies.lock"
lockfile_backup="$stage_dir/dependencies.lock.original"
cp -- "$lockfile" "$lockfile_backup"
cleanup_release() {
  local exit_status=$?
  trap - EXIT
  if ! cmp -s -- "$lockfile_backup" "$lockfile"; then
    if python3 - "$lockfile_backup" "$lockfile" <<'PY'
import sys
from pathlib import Path

def without_target(path):
    lines = Path(path).read_text(encoding="utf-8").splitlines(keepends=True)
    targets = [index for index, line in enumerate(lines) if line.startswith("target:")]
    if len(targets) != 1:
        raise SystemExit(1)
    lines[targets[0]] = "target: <target>\n"
    return "".join(lines)

if without_target(sys.argv[1]) != without_target(sys.argv[2]):
    raise SystemExit(1)
PY
    then
      cp -- "$lockfile_backup" "$lockfile"
      printf 'Restored dependencies.lock target metadata changed by the multi-target build.\n'
    else
      printf 'dependencies.lock changed beyond target metadata; left it in place for review.\n' >&2
      exit_status=1
    fi
  fi
  rm -rf -- "$stage_dir"
  exit "$exit_status"
}
trap cleanup_release EXIT

unset IDF_TARGET

for target in esp32c3 esp32c5 esp32c6 esp32s3; do
  build_dir="$repo_dir/build-release-$target"
  sdkconfig="$build_dir/sdkconfig"
  factory_name="dipstick-xiao-$target-factory.bin"

  printf '\nBuilding %s release image from %s\n' "$target" "$release_ref"
  idf.py -B "$build_dir" -D "SDKCONFIG=$sdkconfig" set-target "$target"
  idf.py -B "$build_dir" -D "SDKCONFIG=$sdkconfig" build
  idf.py -B "$build_dir" -D "SDKCONFIG=$sdkconfig" merge-bin -o "$factory_name"

  python3 - "$sdkconfig" "$build_dir/CMakeCache.txt" "$target" <<'PY'
import sys
from pathlib import Path

sdkconfig, cmake_cache, target = sys.argv[1:]
if f'CONFIG_IDF_TARGET="{target}"' not in Path(sdkconfig).read_text(encoding="utf-8"):
    raise SystemExit(f"sdkconfig does not select the expected target: {target}")
if f"IDF_TARGET:STRING={target}" not in Path(cmake_cache).read_text(encoding="utf-8"):
    raise SystemExit(f"CMake cache does not select the expected target: {target}")
PY

  factory_image="$build_dir/$factory_name"
  if [[ ! -s "$factory_image" ]]; then
    printf 'Expected factory image was not generated: %s\n' "$factory_image" >&2
    exit 1
  fi
  cp -- "$factory_image" "$stage_dir/$factory_name"
done

archive_name="nanovna-dipstick-webflasher-$release_id.zip"
sdcard_archive_name="nanovna-dipstick-sdcard-$release_id.zip"
python3 - "$stage_dir" "$repo_dir/webflasher" "$release_ref" "$archive_name" <<'PY'
import hashlib
import json
from datetime import datetime, timezone
import subprocess
import shutil
import sys
import zipfile
from pathlib import Path
from urllib.parse import urlparse

stage_dir = Path(sys.argv[1])
source_dir = Path(sys.argv[2])
release_version = sys.argv[3]
archive_name = sys.argv[4]
expected = {
    "ESP32-C3": "dipstick-xiao-esp32c3-factory.bin",
    "ESP32-C5": "dipstick-xiao-esp32c5-factory.bin",
    "ESP32-C6": "dipstick-xiao-esp32c6-factory.bin",
    "ESP32-S3": "dipstick-xiao-esp32s3-factory.bin",
}

for filename in expected.values():
    image = stage_dir / filename
    if not image.is_file() or image.stat().st_size == 0:
        raise SystemExit(f"Missing or empty factory image: {image}")

source_manifest = json.loads((source_dir / "manifest.json").read_text(encoding="utf-8"))
builds = source_manifest.get("builds", [])
targets = [build.get("chipFamily") for build in builds]
if len(targets) != len(set(targets)) or set(targets) != set(expected):
    raise SystemExit(f"Manifest targets differ from expected targets: {targets}")
for build in builds:
    target = build["chipFamily"]
    parts = build.get("parts", [])
    if len(parts) != 1:
        raise SystemExit(f"Expected exactly one factory image part for {target}")
    filename = Path(urlparse(parts[0]["path"]).path).name
    if filename != expected[target] or not (stage_dir / filename).is_file():
        raise SystemExit(f"Manifest firmware is missing or mismatched: {target}: {parts[0]['path']}")

package_dir = stage_dir / "webflasher"
firmware_dir = package_dir / "firmware"
firmware_dir.mkdir(parents=True)
for filename in ("index.html", "project.html", "style.css", "manifest.json"):
    source = source_dir / filename
    if not source.is_file():
        raise SystemExit(f"Missing web flasher file: {source}")
    shutil.copy2(source, package_dir / filename)
assets_source = source_dir / "assets"
if not assets_source.is_dir():
    raise SystemExit(f"Missing web flasher assets directory: {assets_source}")
shutil.copytree(assets_source, package_dir / "assets")
for filename in expected.values():
    shutil.copy2(stage_dir / filename, firmware_dir / filename)

package_manifest_path = package_dir / "manifest.json"
package_manifest = json.loads(package_manifest_path.read_text(encoding="utf-8"))
package_manifest["version"] = release_version
package_manifest["release_url"] = f"https://github.com/RobertRupa/NanoVNA-DipStick-ESP32-Companion/releases/tag/{release_version}"
for build in package_manifest["builds"]:
    for part in build["parts"]:
        part["path"] = f"firmware/{expected[build['chipFamily']]}"
package_manifest_path.write_text(json.dumps(package_manifest, indent=2) + "\n", encoding="utf-8")

catalog = {
    "build": {
        "ref": release_version,
        "commit": subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip(),
        "built_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
    },
    "bundled": True,
    "releases": [{"tag": release_version, "manifest": "manifest.json"}],
}
(package_dir / "releases.json").write_text(json.dumps(catalog, indent=2) + "\n", encoding="utf-8")

archive_path = stage_dir / archive_name
with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
    for path in sorted(package_dir.rglob("*")):
        if path.is_file():
            archive.write(path, path.relative_to(stage_dir).as_posix())

with zipfile.ZipFile(archive_path) as archive:
    if archive.testzip() is not None:
        raise SystemExit(f"Web flasher ZIP has a corrupt member: {archive.testzip()}")
    names = set(archive.namelist())
    required = {
        "webflasher/index.html",
        "webflasher/project.html",
        "webflasher/style.css",
        "webflasher/manifest.json",
        "webflasher/releases.json",
        *(f"webflasher/firmware/{filename}" for filename in expected.values()),
    }
    if not required.issubset(names) or not any(name.startswith("webflasher/assets/") for name in names):
        raise SystemExit("Web flasher ZIP is missing required site files, assets, or firmware images")
    zipped_manifest = json.loads(archive.read("webflasher/manifest.json"))
    zipped_builds = zipped_manifest.get("builds", [])
    zipped_targets = [build.get("chipFamily") for build in zipped_builds]
    if zipped_manifest.get("version") != release_version:
        raise SystemExit("Packaged manifest version does not match the release")
    if len(zipped_targets) != len(set(zipped_targets)) or set(zipped_targets) != set(expected):
        raise SystemExit(f"Packaged manifest targets differ from expected targets: {zipped_targets}")
    for build in zipped_builds:
        target = build["chipFamily"]
        parts = build.get("parts", [])
        if len(parts) != 1 or parts[0].get("path") != f"firmware/{expected[target]}":
            raise SystemExit(f"Packaged manifest path is invalid for {target}")
        zipped_image = archive.read(f"webflasher/{parts[0]['path']}")
        source_image = (stage_dir / expected[target]).read_bytes()
        if hashlib.sha256(zipped_image).digest() != hashlib.sha256(source_image).digest():
            raise SystemExit(f"Packaged firmware differs from the release image for {target}")

print(f"Validated four factory images and {archive_path}")
PY

python3 tools/package_sdcard_release.py "$repo_dir/sdcard" "$stage_dir/$sdcard_archive_name"

for filename in \
  dipstick-xiao-esp32c3-factory.bin \
  dipstick-xiao-esp32c5-factory.bin \
  dipstick-xiao-esp32c6-factory.bin \
  dipstick-xiao-esp32s3-factory.bin \
  "$archive_name" \
  "$sdcard_archive_name"; do
  mv -f -- "$stage_dir/$filename" "$output_dir/$filename"
done

printf '\nRelease assets for %s are in %s\n' "$release_ref" "$output_dir"
sha256sum \
  "$output_dir/dipstick-xiao-esp32c3-factory.bin" \
  "$output_dir/dipstick-xiao-esp32c5-factory.bin" \
  "$output_dir/dipstick-xiao-esp32c6-factory.bin" \
  "$output_dir/dipstick-xiao-esp32s3-factory.bin" \
  "$output_dir/$archive_name" \
  "$output_dir/$sdcard_archive_name"