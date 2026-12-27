#!/usr/bin/env bash
# Compila y ejecuta el test C host del protocolo OTA v2 con los vectores dorados.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
python3 "$root/scripts/gen_ota_golden_h.py" \
  --vectors "$root/tests/vectors/ota_golden.json" --out "$tmp/ota_golden.h"
cc -std=c11 -Wall -Wextra -Werror -I"$root" -I"$tmp" \
  "$root/main/protocol_ota.c" "$root/tests/test_protocol_ota_host.c" -o "$tmp/ota_host"
"$tmp/ota_host"
