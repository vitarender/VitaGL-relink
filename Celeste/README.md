# Celeste — vitaGL / vitaShaRK Relink Kit

LGPL-3.0 relink kit for **Celeste**. This folder contains the precompiled object archive (`libceleste_app.a`) and relinking scripts so you can relink the executable (`eboot.bin`) against your own or a modified build of **vitaGL** and **vitaShaRK** without needing the closed-source application code.

## Reference `vitaGL` / `vitaShaRK` Build Info

```text
vitaGL e1473ff with tools/vitagl_patches/e1473ff_celeste.patch applied, built by tools/build_vitagl.py with
SOFTFP_ABI=1 NO_DEBUG=1 NO_SPLASHSCREEN=1 HAVE_SHADER_CACHE=1 (compiled shaders kept in
ux0:data/celeste/shader_cache, src/vita_gl.c) USE_SCRATCH_MEMORY=1 (GL_STREAM_DRAW buffers from the
circular pool; src/vita_gl.c keeps GL_DYNAMIC_* out, conf.ini streampool=0 turns it off). The patch:
- moves the whole vertices of a packed vertex buffer's attribute offsets into the stream address.
  SceGxmVertexAttribute.offset has 16 bits, and FNA3D (which gets no base vertex draws from vitaGL:
  glDrawElementsInstancedBaseVertex is missing) moves the attribute pointers by base vertex * stride.
  So a SpriteBatch draw starting past vertex 2730 (24-byte vertices) read garbage: in Celeste, when the
  dash's trail split the level's batch, the solid tiles, Madeline and the spikes after it disappeared;
- gives a framebuffer without a depth/stencil attachment a depth surface without memory (on-chip
  depth only, as DEPTH_STENCIL_HACK does for every surface), so 2D render targets take no hidden
  depth buffer;
- adds vglSetNextSceneRegion(x_max, y_max): the next scene on a framebuffer gets that valid region
  (sceGxmBeginScene), so the GPU loads and stores only those tiles. Celeste redraws a light's
  256x256 cell of its 1024x1024 light buffer almost every frame (src/gl_prof.c, Lighting.cs);
- the emergency allocation path (no memory in any pool: glFinish, then the frees deferred for the
  frames in flight done early) no longer sleeps 1 s per try (up to 4: the 1-4 s freezes on entering
  Farewell's j-16): it waits for the garbage collector cycle it asked for (counted cycles; the
  collector's semaphore cannot tell), at most the second it slept;
- adds vglSetAllocFailCallback: called when the GPU mapped pools are full, before newlib's heap
  (the runtime's) and that path; src/vita_gl.c gives back its video memory reserve there and the
  pools are tried again;
- adds vglGetMemStats: emergency path entries/failures/time and the circular pool's peak use per
  frame and overflowed frames (the "mem:" log line);
- with scratch memory, a glBufferSubData into a stream buffer reserved in an earlier frame takes a
  new reservation instead of writing in place (that slice is handed out again 3 frames on; an
  overflowed reservation is freed 4 frames on). FNA3D re-specifies before each upload; SpriteBatch's
  Immediate sprites (the overworld vignette) write without it;
- rounds circular pool reservations up to 16 bytes, so stream buffers start aligned as their own
  blocks did (a user index buffer of 6 * n bytes would misalign the next vertex buffer);
- a glBufferSubData past a buffer's end grows the buffer (new memory, its bytes kept) instead of
  writing past it: src/vita_gl.c re-specifies a stream buffer on a Discard only as far as the upload
  that follows reaches, where FNA3D re-specifies all of it (192 KiB per SpriteBatch flush, 1-2 MiB
  per user primitive draw after Farewell; conf.ini streamfit=0 keeps that), and SKIP_ERROR_HANDLING
  would let a later upload past that end write over the next memory; counted in vglGetMemStats
  (buffer_grows, the mem line's "buffer grows").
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
