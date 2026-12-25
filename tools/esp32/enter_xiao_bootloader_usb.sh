#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'Usage: %s esp32c3|esp32c5|esp32c6 PORT\n' "$0"
  printf 'Enter the selected XIAO ESP32 ROM bootloader over USB without flashing.\n'
}

if [[ ${1:-} == "--help" ]]; then
  usage
  exit 0
fi

if [[ $# -ne 2 ]]; then
  usage >&2
  exit 2
fi

target=$1
port=$2
case "$target" in
  esp32c3|esp32c5|esp32c6) ;;
  *)
    printf 'Unsupported target: %s\n' "$target" >&2
    usage >&2
    exit 2
    ;;
esac

if ! command -v python >/dev/null 2>&1; then
  printf 'Activate the ESP-IDF environment so python and esptool are available.\n' >&2
  exit 2
fi

printf 'Requesting %s ROM download mode on %s; flash contents will not be changed.\n' \
  "$target" "$port"
python -m esptool --chip "$target" --port "$port" --before default-reset \
  --after no-reset --no-stub chip-id
printf 'ROM bootloader is active; use the matching target when flashing.\n'