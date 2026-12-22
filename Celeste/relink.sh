#!/usr/bin/env bash
set -euo pipefail

# Relink script for Celeste (LGPL-3.0 vitaGL / vitaShaRK relink kit)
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

echo "Linking celeste with:"
echo "  libvitaGL.a    = $VITAGL_LIB"
echo "  libvitashark.a = $VITASHARK_LIB"

"$VITASDK/bin/arm-vita-eabi-gcc" \
  -Wl,-q \
  -fsigned-char \
  -fno-fast-math \
  -fno-short-enums \
  -O2 \
  -Wl,-z,nocopyreloc \
  -Wl,--wrap=SDL_GL_GetProcAddress \
  -Wl,--wrap=vglInitExtended \
  -Wl,--wrap=FNA3D_CreateEffect \
  -Wl,--wrap=SDL_GL_SetSwapInterval \
  -Wl,--wrap=SDL_CreateWindow \
  -Wl,--wrap=SDL_SetWindowSize \
  -Wl,--wrap=SDL_GetBasePath \
  -Wl,--wrap=SDL_GetPrefPath \
  -Wl,--wrap=FNA3D_CreateTexture2D \
  -Wl,--wrap=FNA3D_SetTextureData2D \
  -Wl,--wrap=FNA3D_AddDisposeTexture \
  -Wl,--wrap=sceCtrlPeekBufferPositive \
  -Wl,--wrap=sceCtrlPeekBufferPositiveExt2 \
  -Wl,--wrap=SDL_PollEvent \
  -Wl,--wrap=SDL_GL_SwapWindow \
  -Wl,--wrap=FNA3D_DrawIndexedPrimitives \
  -Wl,--wrap=FNA3D_DrawPrimitives \
  -Wl,--wrap=FNA3D_SetVertexBufferData \
  -Wl,--wrap=FNA3D_SetIndexBufferData \
  -Wl,--wrap=FNA3D_ApplyEffect \
  -Wl,--wrap=FNA3D_SetRenderTargets \
  -Wl,--wrap=FNA3D_ResolveTarget \
  -Wl,--wrap=FNA3D_Clear \
  -Wl,--wrap=FNA3D_SwapBuffers \
  -Wl,--wrap=FNA3D_GetTextureData2D \
  -Wl,--wrap=FNA3D_ApplyVertexBufferBindings \
  -Wl,--wrap=FNA3D_VerifySampler \
  -Wl,--wrap=FNA3D_SetBlendState \
  -Wl,--wrap=FNA3D_SetDepthStencilState \
  -Wl,--wrap=FNA3D_ApplyRasterizerState \
  -Wl,--no-enum-size-warning \
  -Wl,--whole-archive "$SCRIPT_DIR/libceleste_app.a" -Wl,--no-whole-archive \
  -Wl,--whole-archive \
  "$SCRIPT_DIR/deps"/libfna3d.a \
  -Wl,--no-whole-archive \
  "$SCRIPT_DIR/deps"/libSDL2.a \
  "$VITAGL_LIB" \
  "$VITASHARK_LIB" \
  -lSceShaccCgExt \
  -lmathneon \
  -ltaihen_stub \
  -lSceShaccCg_stub \
  -lstdc++ \
  -lkubridge_stub_weak \
  -lSceVshBridge_stub \
  -lpthread \
  -lz \
  -lm \
  -lSceKernelDmacMgr_stub \
  -lSceAppMgr_stub \
  -lSceSysmodule_stub \
  -lSceIofilemgr_stub \
  -lSceRtc_stub \
  -lScePower_stub \
  -lSceGxm_stub \
  -lSceDisplay_stub \
  -lSceCtrl_stub \
  -lSceTouch_stub \
  -lSceAudio_stub \
  -lSceAudioIn_stub \
  -lSceHid_stub \
  -lSceMotion_stub \
  -lSceIme_stub \
  -lSceAppUtil_stub \
  -lSceCommonDialog_stub \
  -lSceNpTrophy_stub \
  -o "$OUT_DIR/celeste.elf"

"$VITASDK/bin/vita-elf-create" "$OUT_DIR/celeste.elf" "$OUT_DIR/celeste.velf"
"$VITASDK/bin/vita-make-fself" -c "$OUT_DIR/celeste.velf" "$OUT_DIR/eboot.bin"
rm -f "$OUT_DIR/celeste.elf" "$OUT_DIR/celeste.velf"

echo "Done: $OUT_DIR/eboot.bin"
