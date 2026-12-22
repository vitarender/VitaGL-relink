> [!WARNING]
> **Status: Unfinished Port**

# Katana Zero — vitaGL / vitaShaRK Relink Kit

LGPL-3.0 relink kit for **Katana Zero**. This folder contains the precompiled object archive (`libkatanazero_app.a`) and relinking scripts so you can relink the executable (`eboot.bin`) against your own or a modified build of **vitaGL** and **vitaShaRK** without needing the closed-source application code.

## Reference `vitaGL` / `vitaShaRK` Build Info

```text
vitaGL e1473ff built by tools/build_vitagl.py with -DHAVE_SOFTFP_ABI -DSKIP_ERROR_HANDLING -DSKIP_SPLASHSCREEN -DHAVE_SHARED_RENDERTARGETS -DDEPTH_STENCIL_HACK -DENABLE_LEGACY_PIPELINE -DHAVE_SINGLE_THREADED_GC -DHAVE_SHADER_CACHE
Patched (see PATCHES in the script): source/utils/gpu_utils.c, source/utils/gpu_utils.h, source/utils/mem_utils.c, source/gxm.c, source/framebuffers.c, source/textures.c, source/shared.h
vitaShaRK df24065 built alongside it.
Licenses: vitaGL LGPL-3.0 (COPYING, COPYING.LESSER in its repository); vitaShaRK see its LICENSE.
```

## Modified `vitaGL` Source Patches

This port uses a patched build of `vitaGL`. Per LGPL-3.0 Section 4, the complete patch files and build helper are included in [`vitagl_patches/`](vitagl_patches/):

- Apply the patch/script to upstream [Rinnegatamante/vitaGL](https://github.com/Rinnegatamante/vitaGL) (at the commit listed below) and [Rinnegatamante/vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK) to rebuild `libvitaGL.a` and `libvitashark.a` with `vitasdk-softfp`.

## Bundled Open-Source Static Dependencies (`deps/`)

Prebuilt soft-float static archives of the open-source third-party libraries required by the linker are included in `deps/` so relinking works out of the box with a standard `vitasdk-softfp` installation.

## Requirements

- **`vitasdk-softfp`** (soft-float ABI VitaSDK) with `VITASDK` environment variable set.
- Your own soft-float builds of `libvitaGL.a` (`SOFTFP_ABI=1`) and `libvitashark.a`.

## How to Relink (`eboot.bin`)

### Linux / macOS / MSYS2
```bash
export VITASDK=/path/to/vitasdk-softfp
chmod +x relink.sh
./relink.sh /path/to/libvitaGL.a /path/to/libvitashark.a
```

### Windows (PowerShell)
```powershell
$env:VITASDK = "C:\path\to\vitasdk-softfp"
powershell -ExecutionPolicy Bypass -File .\relink.ps1 -VitaGLLib "C:\path\to\libvitaGL.a" -VitaSharkLib "C:\path\to\libvitashark.a"
```

Replace the resulting `eboot.bin` inside the installed VPK / `ux0:app/<TITLEID>/eboot.bin`.

## Licenses

- **vitaGL** and **vitaShaRK** by Rinnegatamante are licensed under the **GNU Lesser General Public License v3.0 (LGPL-3.0)** — see [`../COPYING.LESSER`](../COPYING.LESSER) and [`../COPYING`](../COPYING).
