#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s PORT\n' "$0"
  printf 'Build and flash the XIAO ESP32-C5, then perform a full watchdog reset.\n'
}

if [[ ${1:-} == "--help" ]]; then
  usage
  exit 0
fi

if [[ $# -ne 1 ]]; then
  usage >&2
  exit 2
fi

port=$1
repo_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
build_dir="$repo_dir/build-xiao-c5"

if ! command -v idf.py >/dev/null 2>&1 || ! command -v python >/dev/null 2>&1; then
  printf 'Activate ESP-IDF 6.1.0 before running this script.\n' >&2
  exit 2
fi

if [[ ! -f "$build_dir/sdkconfig" ]] || ! grep -Fqx 'CONFIG_IDF_TARGET="esp32c5"' "$build_dir/sdkconfig"; then
  printf 'Expected an ESP32-C5 configuration at %s/sdkconfig.\n' "$build_dir" >&2
  printf 'Configure build-xiao-c5 for target esp32c5 before flashing.\n' >&2
  exit 2
fi

(
  cd "$repo_dir"
  idf.py -B "$build_dir" -D "SDKCONFIG=$build_dir/sdkconfig" build
)

(
  cd "$build_dir"
  python -m esptool --chip esp32c5 --port "$port" --baud "${ESPBAUD:-460800}" \
    --before default-reset --after watchdog-reset write-flash @flash_args
)