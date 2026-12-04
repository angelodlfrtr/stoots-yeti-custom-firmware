#!/usr/bin/env bash
# CLI build for all firmware variants, with flash/RAM usage report.
# The normal build path is the MPLAB X IDE; this script exists because on
# NixOS the MPLAB-bundled `make` only runs inside MPLAB's FHS wrapper, and
# because the full BATT_CAL=1 build only fits with size optimization — always check
# that both variants still fit after any change.
#
# Toolchain: `nix develop` (or direnv) puts xc8-cc on PATH and exports DFP;
# `nix build` runs this script inside the sandbox. Without Nix, point the
# variables at your own installs:
#   XC8=/opt/microchip/xc8/v4.00/bin/xc8-cc \
#   DFP=/opt/microchip/mplabx/v6.30/packs/Microchip/PIC12-16F1xxx_DFP/1.8.254/xc8 \
#   ./build.sh
#
# Exits non-zero on any compiler error or warning: the project's bar is a
# clean compile that fits the chip.

set -euo pipefail
cd "$(dirname "$0")"

: "${XC8:=$(command -v xc8-cc || true)}"
: "${DFP:=}"
[[ -n "$XC8" ]] || {
  echo "xc8-cc not found: run 'nix develop' or set XC8=/path/to/xc8-cc" >&2
  exit 1
}
[[ -n "$DFP" ]] || {
  echo "DFP not set: run 'nix develop' or set DFP=/path/to/PIC12-16F1xxx_DFP/<version>/xc8" >&2
  exit 1
}

OUT=build/cli
mkdir -p "$OUT"

cflags=(-mcpu=12F1501 "-mdfp=$DFP" -std=c99 -Wall -ginhx32)
status=0

compile() { # <label> <opt> <src> <hex>
  echo "=== $1 ==="
  local log rc=0
  log=$("$XC8" "${cflags[@]}" "-O$2" -o "$OUT/$4" "$3" 2>&1) || rc=$?
  grep -E 'warning|error|Program space|Data space' <<<"$log" || true
  if [[ "$rc" -ne 0 ]]; then
    echo "--- compiler exited with status $rc, full output:"
    echo "$log"
    status=1
  elif grep -qE 'warning|error' <<<"$log"; then
    status=1
  fi
  echo
}

# Both variants are forced from whatever BATT_CAL currently is in main.c
# (the file ships with 1 since the bench calibration; the IDE builds it as-is).

# 1. Lite variant (BATT_CAL 0), fits at -O0
sed -E 's/(#define BATT_CAL[[:space:]]+)[01]/\10/' main.c >"$OUT/main_nocal.c"
compile "main.c  BATT_CAL=0  -O0  -> $OUT/yeti.hex" 0 "$OUT/main_nocal.c" yeti.hex

# 2. Full variant (BATT_CAL 1) — needs -Os (overflows at -O2 and below)
sed -E 's/(#define BATT_CAL[[:space:]]+)[01]/\11/' main.c >"$OUT/main_cal.c"
compile "main.c  BATT_CAL=1  -Os  -> $OUT/yeti_full.hex" s "$OUT/main_cal.c" yeti_full.hex

# 3. Full variant with the self-learning thermal reference (TS_REF_* = 0):
#    what another lamp runs before its own reference is captured. Built
#    only to prove it still fits; not meant to be flashed on this lamp.
sed -E 's/(#define TS_REF_[AM]0[[:space:]]+)[0-9]+/\10/' "$OUT/main_cal.c" >"$OUT/main_learn.c"
compile "main.c  self-learning  -Os  -> $OUT/yeti_learn.hex" s "$OUT/main_learn.c" yeti_learn.hex

# 4. Throwaway calibration firmware
compile "calibration.c       -O0  -> $OUT/calibration.hex" 0 calibration.c calibration.hex

if [[ "$status" -ne 0 ]]; then
  echo "BUILD FAILED: compiler errors or warnings above" >&2
  exit 1
fi
echo "hex files in $OUT/ — flash yeti_full.hex once calibrated (see TESTING.md)"
