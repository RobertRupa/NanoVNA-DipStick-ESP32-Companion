#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s [OUTPUT_DIR]\n' "$0"
  printf 'Build release factory images for all supported XIAO targets.\n'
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

for command_name in git idf.py python python3 zip sha256sum; do
  if ! command -v "$command_name" >/dev/null 2>&1; then
    printf 'Required command not found: %s\n' "$command_name" >&2
    if [[ $command_name == idf.py || $command_name == python ]]; then
      printf 'Activate the ESP-IDF environment before running this script.\n' >&2
    fi
    exit 2
  fi
done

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

unset IDF_TARGET

for target in esp32c3 esp32c5 esp32c6 esp32s3; do
  build_dir="$repo_dir/build-release-$target"
  sdkconfig="$build_dir/sdkconfig"
  factory_name="dipstick-xiao-$target-factory.bin"

  printf '\nBuilding %s release image from %s\n' "$target" "$release_ref"
  idf.py -B "$build_dir" -D "SDKCONFIG=$sdkconfig" set-target "$target"
  idf.py -B "$build_dir" -D "SDKCONFIG=$sdkconfig" build
  idf.py -B "$build_dir" -D "SDKCONFIG=$sdkconfig" merge-bin -o "$factory_name"

  factory_image="$build_dir/$factory_name"
  if [[ ! -s "$factory_image" ]]; then
    printf 'Expected factory image was not generated: %s\n' "$factory_image" >&2
    exit 1
  fi
  cp -- "$factory_image" "$output_dir/$factory_name"
done

tmp_dir=$(mktemp -d "$output_dir/.webflasher.XXXXXX")
trap 'rm -rf -- "$tmp_dir"' EXIT
package_dir="$tmp_dir/webflasher"
mkdir -p -- "$package_dir/firmware"
cp -- webflasher/index.html webflasher/style.css webflasher/manifest.json "$package_dir/"
cp -R -- webflasher/assets "$package_dir/"
cp -- \
  "$output_dir/dipstick-xiao-esp32c3-factory.bin" \
  "$output_dir/dipstick-xiao-esp32c5-factory.bin" \
  "$output_dir/dipstick-xiao-esp32c6-factory.bin" \
  "$output_dir/dipstick-xiao-esp32s3-factory.bin" \
  "$package_dir/firmware/"

python3 - "$package_dir/manifest.json" "$release_ref" <<'PY'
import json
import sys
from pathlib import Path

manifest_path = Path(sys.argv[1])
manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
manifest["version"] = sys.argv[2]
for build in manifest["builds"]:
    for part in build["parts"]:
        part["path"] = f"firmware/{Path(part['path']).name}"
manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
PY

archive_name="nanovna-dipstick-webflasher-$release_id.zip"
(cd "$tmp_dir" && zip -qr "$tmp_dir/$archive_name" webflasher)
mv -- "$tmp_dir/$archive_name" "$output_dir/$archive_name"

printf '\nRelease assets for %s are in %s\n' "$release_ref" "$output_dir"
sha256sum \
  "$output_dir/dipstick-xiao-esp32c3-factory.bin" \
  "$output_dir/dipstick-xiao-esp32c5-factory.bin" \
  "$output_dir/dipstick-xiao-esp32c6-factory.bin" \
  "$output_dir/dipstick-xiao-esp32s3-factory.bin" \
  "$output_dir/$archive_name"