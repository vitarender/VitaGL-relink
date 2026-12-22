#!/usr/bin/env bash
set -euo pipefail

# Relink script for Katana Zero (LGPL-3.0 vitaGL / vitaShaRK relink kit)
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

echo "Linking katanazero with:"
echo "  libvitaGL.a    = $VITAGL_LIB"
echo "  libvitashark.a = $VITASHARK_LIB"

"$VITASDK/bin/arm-vita-eabi-gcc" \
  -Wl,-q \
  -Wl,-q,--wrap,memcpy,--allow-multiple-definition,--wrap,memmove,--wrap,memset \
  -O3 \
  -mfloat-abi=softfp \
  -Wl,--wrap,sceGxmBeginScene,--wrap,sceGxmEndScene \
  -Wl,-z,nocopyreloc \
  -Wl,--whole-archive "$SCRIPT_DIR/libkatanazero_app.a" -Wl,--no-whole-archive \
  "-L$SCRIPT_DIR/deps" \
  -Wl,--whole-archive \
  -lpthread \
  -Wl,--no-whole-archive \
  -lOpenSLES \
  -lsndfile \
  -lopenal \
  -lm \
  -lz \
  -lFLAC \
  -lvorbis \
  -lvorbisfile \
  -lvorbisenc \
  -logg \
  -lbz2 \
  -lzstd \
  "$VITAGL_LIB" \
  -lstdc++ \
  "$VITASHARK_LIB" \
  -lSceShaccCgExt \
  -lmathneon \
  -lmpg123 \
  -lcurl \
  -lssl \
  -lcrypto \
  -ltaihen_stub \
  -lkubridge_stub \
  -lSceAppMgr_stub \
  -lSceAppUtil_stub \
  -lSceAudio_stub \
  -lSceAudioIn_stub \
  -lSceCtrl_stub \
  -lSceCommonDialog_stub \
  -lSceDisplay_stub \
  -lSceKernelDmacMgr_stub \
  -lSceFios2_stub \
  -lSceGxm_stub \
  -lSceMotion_stub \
  -lSceNet_stub \
  -lSceRegistryMgr_stub \
  -lSceShaccCg_stub \
  -lSceSysmodule_stub \
  -lScePower_stub \
  -lSceTouch_stub \
  -lSceVshBridge_stub \
  -lSceAvPlayer_stub \
  -lSceNpTrophy_stub \
  -o "$OUT_DIR/katanazero.elf"

"$VITASDK/bin/vita-elf-create" "$OUT_DIR/katanazero.elf" "$OUT_DIR/katanazero.velf"
"$VITASDK/bin/vita-make-fself" -c "$OUT_DIR/katanazero.velf" "$OUT_DIR/eboot.bin"
rm -f "$OUT_DIR/katanazero.elf" "$OUT_DIR/katanazero.velf"

echo "Done: $OUT_DIR/eboot.bin"
