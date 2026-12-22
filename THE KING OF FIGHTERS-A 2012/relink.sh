#!/usr/bin/env bash
set -euo pipefail

# Relink script for THE KING OF FIGHTERS-A 2012 (LGPL-3.0 vitaGL / vitaShaRK relink kit)
# Usage: ./relink.sh [path/to/libvitaGL.a] [path/to/libvitashark.a]

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
VITASDK="${VITASDK:?Please set VITASDK to your vitasdk-softfp installation}"
VITAGL_LIB="${1:-${VITAGL_LIB:-$VITASDK/arm-vita-eabi/lib/libvitaGL.a}}"
VITASHARK_LIB="${2:-${VITASHARK_LIB:-$VITASDK/arm-vita-eabi/lib/libvitashark.a}}"
OUT_DIR="${OUT_DIR:-$SCRIPT_DIR}"

if [ ! -f "$VITAGL_LIB" ]; then
  echo "ERROR: libvitaGL.a not found at: $VITAGL_LIB" >&2
  exit 1
fi
if [ ! -f "$VITASHARK_LIB" ]; then
  echo "ERROR: libvitashark.a not found at: $VITASHARK_LIB" >&2
  exit 1
fi

echo "Linking kof2012 with:"
echo "  libvitaGL.a    = $VITAGL_LIB"
echo "  libvitashark.a = $VITASHARK_LIB"

"$VITASDK/bin/arm-vita-eabi-gcc" \
  -Wl,-q \
  -fsigned-char \
  -fno-fast-math \
  -O2 \
  -Wl,-z,nocopyreloc \
  -Wl,--whole-archive "$SCRIPT_DIR/libkof2012_app.a" -Wl,--no-whole-archive \
  "$VITAGL_LIB" \
  "$VITASHARK_LIB" \
  -lSceShaccCgExt \
  -lmathneon \
  -ltaihen_stub \
  -lSceShaccCg_stub \
  -lstdc++ \
  -lSceKernelDmacMgr_stub \
  -lSceAppMgr_stub \
  -lkubridge_stub_weak \
  -lSceVshBridge_stub \
  -lpthread \
  -lz \
  -lm \
  -lSceDisplay_stub \
  -lSceCtrl_stub \
  -lSceTouch_stub \
  -lSceAudio_stub \
  -lSceGxm_stub \
  -lScePower_stub \
  -lSceAppUtil_stub \
  -lSceCommonDialog_stub \
  -lSceSysmodule_stub \
  -lSceIofilemgr_stub \
  -lSceRtc_stub \
  -lSceVideodec_stub \
  -lSceAudiodec_stub \
  -o "$OUT_DIR/kof2012.elf"

"$VITASDK/bin/vita-elf-create" "$OUT_DIR/kof2012.elf" "$OUT_DIR/kof2012.velf"
"$VITASDK/bin/vita-make-fself" -c "$OUT_DIR/kof2012.velf" "$OUT_DIR/eboot.bin"
rm -f "$OUT_DIR/kof2012.elf" "$OUT_DIR/kof2012.velf"

echo "Done: $OUT_DIR/eboot.bin"
