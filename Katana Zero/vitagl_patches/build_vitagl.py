#!/usr/bin/env python3
"""Build vitaGL (and vitaShaRK) the way YoYo Loader's CI does, without make.

YoYo Loader builds vitaGL with
  make SOFTFP_ABI=1 NO_DEBUG=1 SHARED_RENDERTARGETS=1 NO_SPLASHSCREEN=1
       DEPTH_STENCIL_HACK=1 ENABLE_LEGACY_PIPELINE=1
This script compiles the same sources with the same defines, plus
HAVE_SHADER_CACHE=1, and puts
libvitaGL.a, vitaGL.h, libvitashark.a and vitashark.h in third_party/vitagl/,
which CMakeLists.txt uses instead of the SDK copies (other ports share the SDK).

Usage: python tools/build_vitagl.py path/to/vitaGL --shark path/to/vitaShaRK [--vitasdk DIR] [--jobs N]
       [--variant gpuprof]

--variant gpuprof builds the copy for the GPU profiler build (CMake option
KZ_GPUPROF) into third_party/vitagl-gpuprof/ instead: see PATCHES_GPUPROF.

The sources are compiled from a patched copy of the whole source folder (the
checkout stays as it is), so patched headers reach every file.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

THIRD_PARTY = Path(__file__).resolve().parent.parent / "third_party"
PATCH_DIR = Path(__file__).resolve().parent / "vitagl_patches"  # files the patches include

# make variable -> define, as in vitaGL's Makefile
DEFINES = ["-DHAVE_SOFTFP_ABI", "-DSKIP_ERROR_HANDLING", "-DSKIP_SPLASHSCREEN",
           "-DHAVE_SHARED_RENDERTARGETS", "-DDEPTH_STENCIL_HACK", "-DENABLE_LEGACY_PIPELINE",
           # Katana ZERO: single-threaded GC runs synchronously in vglSwapBuffers (<0.01 ms)
           # and eliminates the background GC thread's unsynchronized race on frame_purge_list
           # / frame_elem_purge_idx that corrupted sceClibMspace VRAM after draw_texture_flush().
           "-DHAVE_SINGLE_THREADED_GC",
           # Katana ZERO: compiled shaders are kept (vglSetShaderCachePath), so only the
           # first start pays for the shader compiler
           "-DHAVE_SHADER_CACHE"]


# Katana ZERO: source changes, applied to copies (the checkout stays as it is).
# When a texture does not fit, vitaGL forces garbage collection cycles and
# sleeps 1 s after each request to its collector thread; a room change on a
# Vita froze for 4 s that way (4 cycles). Waiting until the collector hands
# back every request slot ends the wait as soon as the purge is done.
GC_SLEEP = ("\tsceKernelSignalSema(gc_mutex[0], 1);\n\tsceKernelDelayThread(1000000);\n")
GC_WAIT = ("\tsceKernelSignalSema(gc_mutex[0], 1);\n"
           "\tsceKernelWaitSema(gc_mutex[1], FRAME_PURGE_FREQ, NULL);\n"
           "\tsceKernelSignalSema(gc_mutex[1], FRAME_PURGE_FREQ);\n")
# Big RGBA texture pages are kept in the GPU's swizzled layout instead of
# rows (tools/vitagl_patches/kz_swizzle.inc has the code and the reasons):
# gpu_alloc_texture stores them swizzled, and every path that reads or
# writes texture memory row by row first turns such a texture back into a
# linear one. Off unless the loader calls vglKzSetSwizzle (yyl.cfg swizzleTex).
SWZ_INCLUDE = ('#include "texture_swizzler.h"\n',
               '#include "texture_swizzler.h"\n#include "kz_swizzle.inc" // Katana ZERO\n', 1)
SWZ_UPLOAD = ("\tif (texture_data) {\n\t\t// Initializing texture data buffer\n\t\tif (data) {\n"
              "\t\t\tuint8_t *src = (uint8_t *)data;\n\t\t\tuint8_t *dst;\n\t\t\tif (fast_store) {",
              "\tif (texture_data) {\n\t\t// Initializing texture data buffer\n"
              "\t\tGLboolean kz_swz = kz_swizzle_upload(texture_data, data, w, h, format, fast_store, src_bpp, tex);\n"
              "\t\tif (kz_swz) {\n\t\t\t// Katana ZERO: stored swizzled (kz_swizzle.inc)\n\t\t} else if (data) {\n"
              "\t\t\tuint8_t *src = (uint8_t *)data;\n\t\t\tuint8_t *dst;\n\t\t\tif (fast_store) {", 1)
SWZ_DESC = ("\t\ttex->mip_count = 1;\n"
            "\t\tvglInitLinearTexture(&tex->gxm_tex, texture_data, format, w, h, tex->mip_count);\n"
            "\t\tif ((format & 0x9F000000U) == SCE_GXM_TEXTURE_BASE_FORMAT_P8) {\n",
            "\t\ttex->mip_count = 1;\n\t\tif (kz_swz)\n"
            "\t\t\tkz_init_swizzled(&tex->gxm_tex, texture_data, format, w, h);\n\t\telse\n"
            "\t\t\tvglInitLinearTexture(&tex->gxm_tex, texture_data, format, w, h, tex->mip_count);\n"
            "\t\tif ((format & 0x9F000000U) == SCE_GXM_TEXTURE_BASE_FORMAT_P8) {\n", 1)
# vgl_kz_unswizzle returns 0 when there was no memory for the rows and the
# texture is still swizzled: the update is then written at the swizzled places
# (vgl_kz_subimage), and mipmaps, the attachment and the data pointer are
# refused, so nothing ever handles swizzled memory as rows.
SWZ_MIPS = ("void gpu_alloc_mipmaps(int level, texture *tex) {\n",
            "void gpu_alloc_mipmaps(int level, texture *tex) {\n"
            "\tif (!vgl_kz_unswizzle(tex, 2)) // Katana ZERO: mipmaps are made from rows (kz_swizzle.inc)\n"
            "\t\treturn;\n", 1)
SWZ_DECL = ("void gpu_alloc_mipmaps(int level, texture *tex);\n",
            "void gpu_alloc_mipmaps(int level, texture *tex);\n\n"
            "// Katana ZERO: a swizzled texture page back to rows, and a sub-image update of one that stays\n"
            "// swizzled (tools/vitagl_patches/kz_swizzle.inc); plus VRAM purge-on-demand helpers (gxm.c, framebuffers.c)\n"
            "int vgl_kz_unswizzle(texture *tex, int why);\n"
            "void vgl_kz_subimage(texture *tex, GLint level, GLint x0, GLint y0, GLsizei w, GLsizei h, GLenum format,\n"
            "\tGLenum type, const GLvoid *pixels);\n"
            "void vgl_kz_finish_gpu(void);\n"
            "void vgl_kz_rebind_fbo_tex(texture *tex, void *new_data);\n"
            "void vgl_kz_on_free_tex_data(void *data);\n", 1)
KZ_FREE_TEX_HOOK = ("\tif (tex->data != NULL) {\n",
                    "\tif (tex->data != NULL) {\n"
                    "\t\tvgl_kz_on_free_tex_data(tex->data); // Katana ZERO: sync async residency DMA before free\n", 1)
# Always defer freeing texture / FBO backing memory through mark_as_dirty() so
# an FBO colorbuffer (whose tex->last_frame may be OBJ_NOT_USED or stale) is
# never freed via immediate vgl_free() while an in-flight GPU scene is still
# writing pixels into it (which corrupted SceClibMspace headers in VRAM).
KZ_DEFER_TEX_FREE = ("#ifndef TEXTURES_SPEEDHACK\n"
                     "\t\tif (vgl_framecount - tex->last_frame > FRAME_PURGE_FREQ) {\n"
                     "\t\t\tvgl_free(tex->data);\n"
                     "\t\t} else\n"
                     "#endif\n"
                     "\t\t{\n"
                     "\t\t\tmark_as_dirty(tex->data);\n"
                     "\t\t}\n",
                     "\t\tmark_as_dirty(tex->data); // Katana ZERO: always defer GPU texture/FBO free\n", 1)
KZ_DEFER_PAL_FREE = ("#ifndef TEXTURES_SPEEDHACK\n"
                     "\t\tif (vgl_framecount - tex->last_frame > FRAME_PURGE_FREQ) {\n"
                     "\t\t\tvgl_free(tex->palette_data);\n"
                     "\t\t} else\n"
                     "#endif\n"
                     "\t\t{\n"
                     "\t\t\tmark_as_dirty(tex->palette_data);\n"
                     "\t\t}\n",
                     "\t\tmark_as_dirty(tex->palette_data); // Katana ZERO: always defer GPU palette free\n", 1)
KZ_FBO_LAST_FRAME = ("#ifdef HAVE_SHARED_RENDERTARGETS\n"
                     "\t\t\trender_target *fbo_rt = (render_target *)active_write_fb->target;\n",
                     "\t\t\tif (active_write_fb->tex) active_write_fb->tex->last_frame = vgl_framecount; // Katana ZERO\n"
                     "#ifdef HAVE_SHARED_RENDERTARGETS\n"
                     "\t\t\trender_target *fbo_rt = (render_target *)active_write_fb->target;\n", 1)
KZ_MSPACE_ZERO = ("\t\tSceClibMspaceStats stats;\n",
                  "\t\tSceClibMspaceStats stats = {0}; // Katana ZERO: avoid stale stack garbage on error\n", 1)
KZ_ALLOC_TEX = ("\tconst int tex_size = aligned_w * h * bpp;\n\tvoid *texture_data = gpu_alloc_mapped_for_gpu(tex_size);\n",
                "\tconst int tex_size = aligned_w * h * bpp;\n"
                "\tvoid *texture_data = kz_alloc_tex_mem(tex_size, data == NULL, tex); // Katana ZERO (kz_swizzle.inc)\n", 1)
KZ_FINISH_GPU = ("void glFinish(void) {\n"
                 "\tTHREAD_SAFE()\n\n"
                 "\t// Waiting for GPU to finish drawing jobs\n"
                 "\tif (scene_not_flushed) {\n"
                 "\t\tdirty_framebuffer = GL_TRUE;\n"
                 "\t\tscene_reset();\n"
                 "\t\tsceGxmFinish(gxm_context);\n"
                 "\t\tscene_not_flushed = GL_FALSE;\n"
                 "\t}\n"
                 "}\n",
                 "void glFinish(void) {\n"
                 "\tTHREAD_SAFE()\n\n"
                 "\t// Waiting for GPU to finish drawing jobs\n"
                 "\tif (scene_not_flushed) {\n"
                 "\t\tdirty_framebuffer = GL_TRUE;\n"
                 "\t\tscene_reset();\n"
                 "\t\tsceGxmFinish(gxm_context);\n"
                 "\t\tscene_not_flushed = GL_FALSE;\n"
                 "\t}\n"
                 "}\n\n"
                 "// Katana ZERO: finish any open GXM scene and pending transfers without opening a dummy scene\n"
                 "void vgl_kz_finish_gpu(void) {\n"
                 "\tif (needs_end_scene) {\n"
                 "\t\tscene_end();\n"
                 "\t\tneeds_end_scene = GL_FALSE;\n"
                 "\t\tneeds_scene_reset = GL_TRUE;\n"
                 "\t\tscene_not_flushed = GL_FALSE;\n"
                 "\t\tdirty_frag_unifs = 0xFFFFFFFF;\n"
                 "\t\tdirty_vert_unifs = 0xFFFF;\n"
                 "\t\tdirty_shader_frag_unifs = GL_TRUE;\n"
                 "\t\tdirty_shader_vert_unifs = GL_TRUE;\n"
                 "\t}\n"
                 "\tsceGxmFinish(gxm_context);\n"
                 "\tsceGxmTransferFinish();\n"
                 "}\n", 1)
SWZ_SUB = ("#ifndef TEXTURES_SPEEDHACK\n\t// Copying the texture in a new mem location and dirtying old one\n",
           "\tif (!vgl_kz_unswizzle(tex, 1)) { // Katana ZERO: the update below is written row by row (kz_swizzle.inc)\n"
           "\t\tvgl_kz_subimage(tex, level, xoffset, yoffset, width, height, format, type, pixels);\n"
           "\t\treturn;\n\t}\n"
           "#ifndef TEXTURES_SPEEDHACK\n\t// Copying the texture in a new mem location and dirtying old one\n", 1)
SWZ_PTR = ("\t\treturn tex->data;\n\tdefault:\n\t\tSET_GL_ERROR_WITH_RET(GL_INVALID_ENUM, NULL)\n\t}\n}\n\n"
           "void *vglGetTexPaletteDataPointer",
           "\t\tif (!vgl_kz_unswizzle(tex, 4)) // Katana ZERO: callers expect rows (kz_swizzle.inc)\n"
           "\t\t\treturn NULL;\n"
           "\t\treturn tex->data;\n\tdefault:\n\t\tSET_GL_ERROR_WITH_RET(GL_INVALID_ENUM, NULL)\n\t}\n}\n\n"
           "void *vglGetTexPaletteDataPointer", 1)
SWZ_FBO = ("\tcase GL_COLOR_ATTACHMENT0:\n\t\tvglGetTexSizes(&tex->gxm_tex, &fb->width, &fb->height);\n",
           "\tcase GL_COLOR_ATTACHMENT0:\n\t\tif (tex_id && !vgl_kz_unswizzle(tex, 3))\n"
           "\t\t\treturn; // Katana ZERO: render targets are linear, no memory for the rows (kz_swizzle.inc)\n"
           "\t\tvglGetTexSizes(&tex->gxm_tex, &fb->width, &fb->height);\n", 1)
KZ_REBIND_FBO = ("void glReadBuffer(GLenum mode) {\n"
                 "\tTHREAD_SAFE()\n\n"
                 "\tif (!active_read_fb) {\n"
                 "#ifndef SKIP_ERROR_HANDLING\n"
                 "\t\tif (mode != GL_BACK && mode != GL_FRONT) {\n"
                 "\t\t\tSET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, mode)\n"
                 "\t\t}\n"
                 "#endif\n"
                 "\t\tdisplay_read_mode = mode;\n"
                 "\t} else {\n"
                 "#ifndef SKIP_ERROR_HANDLING\n"
                 "\t\tif (mode != GL_COLOR_ATTACHMENT0) {\n"
                 "\t\t\tSET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, mode)\n"
                 "\t\t}\n"
                 "#endif\n"
                 "\t}\n"
                 "}",
                 "void glReadBuffer(GLenum mode) {\n"
                 "\tTHREAD_SAFE()\n\n"
                 "\tif (!active_read_fb) {\n"
                 "#ifndef SKIP_ERROR_HANDLING\n"
                 "\t\tif (mode != GL_BACK && mode != GL_FRONT) {\n"
                 "\t\t\tSET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, mode)\n"
                 "\t\t}\n"
                 "#endif\n"
                 "\t\tdisplay_read_mode = mode;\n"
                 "\t} else {\n"
                 "#ifndef SKIP_ERROR_HANDLING\n"
                 "\t\tif (mode != GL_COLOR_ATTACHMENT0) {\n"
                 "\t\t\tSET_GL_ERROR_WITH_VALUE(GL_INVALID_ENUM, mode)\n"
                 "\t\t}\n"
                 "#endif\n"
                 "\t}\n"
                 "}\n\n"
                 "// Katana ZERO: sync framebuffer surface descriptor after FBO backing texture moves to VRAM (kz_swizzle.inc)\n"
                 "void vgl_kz_rebind_fbo_tex(texture *tex, void *new_data) {\n"
                 "\tfor (int i = 0; i < BUFFERS_NUM; i++) {\n"
                 "\t\tframebuffer *fb = &framebuffers[i];\n"
                 "\t\tif (fb->active && fb->tex == tex) {\n"
                 "\t\t\tfb->data = new_data;\n"
                 "\t\t\tsceGxmColorSurfaceInit(&fb->colorbuffer, get_color_from_texture(vglGetTexFormat(&tex->gxm_tex)),\n"
                 "\t\t\t\tSCE_GXM_COLOR_SURFACE_LINEAR,\n"
                 "\t\t\t\tVGL_FRAMEBUFFER_MSAA(fb) == SCE_GXM_MULTISAMPLE_NONE ? SCE_GXM_COLOR_SURFACE_SCALE_NONE : SCE_GXM_COLOR_SURFACE_SCALE_MSAA_DOWNSCALE,\n"
                 "\t\t\t\tfb->is_float ? SCE_GXM_OUTPUT_REGISTER_SIZE_64BIT : SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,\n"
                 "\t\t\t\tfb->width, fb->height, VGL_ALIGN(fb->width, 8), new_data);\n"
                 "\t\t\tif (in_use_framebuffer == fb || active_write_fb == fb)\n"
                 "\t\t\t\tdirty_framebuffer = GL_TRUE;\n"
                 "\t\t}\n"
                 "\t}\n"
                 "}", 1)
PATCHES = {"source/utils/gpu_utils.c": [(GC_SLEEP, GC_WAIT, 2), SWZ_INCLUDE, KZ_ALLOC_TEX, SWZ_UPLOAD, SWZ_DESC, SWZ_MIPS],
           "source/utils/gpu_utils.h": [SWZ_DECL, KZ_FREE_TEX_HOOK, KZ_DEFER_TEX_FREE, KZ_DEFER_PAL_FREE],
           "source/utils/mem_utils.c": [KZ_MSPACE_ZERO],
           "source/gxm.c": [KZ_FINISH_GPU, KZ_FBO_LAST_FRAME],
           "source/framebuffers.c": [KZ_REBIND_FBO],
           "source/textures.c": [SWZ_SUB, SWZ_PTR],
           "source/shared.h": [SWZ_FBO]}

# Katana ZERO GPU profiler build only (third_party/vitagl-gpuprof): the
# profiler's analysis (psp2-cex-gpues4-prof tools/analyze.py) gives no timing
# for a capture with precomputed draws, and this vitaGL draws every glClear,
# the scissor mask at each scene start and framebuffer blits that way. Each of
# those draws goes out as the same plain draw instead: the precomputed draws
# hold only the clear or blit vertex program (set with sceGxmSetVertexProgram
# just before at every one of these places), a triangle fan of 4 U16 indices
# (depth_clear_indices) and no vertex streams (vgl.c), and a precomputed
# vertex state set with sceGxmSetPrecomputedVertexState stays in effect for a
# plain draw too. Never used for release builds.
PRE_CLEAR = "sceGxmDrawPrecomputed(gxm_context, &clear_draw_state);"
PRE_BLIT = "sceGxmDrawPrecomputed(gxm_context, &blit_draw_state);"
PLAIN = "sceGxmDraw(gxm_context, SCE_GXM_PRIMITIVE_TRIANGLE_FAN, SCE_GXM_INDEX_FORMAT_U16, depth_clear_indices, 4);"
PATCHES_GPUPROF = {**PATCHES, "source/misc.c": [(PRE_CLEAR, PLAIN, 1)],
                   "source/tests.c": [(PRE_CLEAR, PLAIN, 2)], "source/framebuffers.c": [KZ_REBIND_FBO, (PRE_BLIT, PLAIN, 1)]}


def patched_tree(src, tree, patches):
    """A copy of src/source in tree/source with patches (PATCHES or PATCHES_GPUPROF) applied."""
    shutil.copytree(src / "source", tree / "source")
    for rel, edits in patches.items():
        f = tree / rel
        text = f.read_text(encoding="utf-8")
        for old, new, count in edits:
            if text.count(old) != count:
                raise RuntimeError(f"{rel}: expected {count} copies of {old!r}, found {text.count(old)}")
            text = text.replace(old, new)
        f.write_text(text, encoding="utf-8")


def git_hash(src):
    try:
        return subprocess.check_output(["git", "-C", str(src), "rev-parse", "--short", "HEAD"], text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src", type=Path, help="vitaGL source checkout")
    ap.add_argument("--vitasdk", default=os.environ.get("VITASDK", ""), help="vitasdk-softfp root")
    ap.add_argument("--shark", type=Path, required=True, help="vitaShaRK source checkout")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--variant", choices=("release", "gpuprof"), default="release",
                    help="gpuprof: the GPU profiler build's copy, in third_party/vitagl-gpuprof")
    a = ap.parse_args()
    patches = PATCHES_GPUPROF if a.variant == "gpuprof" else PATCHES
    OUT = THIRD_PARTY / ("vitagl-gpuprof" if a.variant == "gpuprof" else "vitagl")
    if not a.vitasdk:
        sys.exit("set VITASDK or pass --vitasdk")
    bin_dir = Path(a.vitasdk) / "bin"
    cc, cxx, ar = (str(bin_dir / f"arm-vita-eabi-{t}") for t in ("gcc", "g++", "gcc-ar"))
    src = a.src.resolve()
    obj_dir = Path(tempfile.mkdtemp(prefix="vitagl_obj_"))
    tree = obj_dir / "tree"
    patched_tree(src, tree, patches)
    cflags = ["-g", "-Wl,-q", "-O3", "-ffast-math", "-mtune=cortex-a9", "-mfpu=neon",
              "-Wno-incompatible-pointer-types", "-Wno-stringop-overflow", "-mfp16-format=ieee",
              f'-DVGL_GIT_HASH="{git_hash(src)}"', "-I" + str(tree / "source"), "-I" + str(PATCH_DIR),
              "-mfloat-abi=softfp"] + DEFINES
    cxxflags = cflags + ["-fexceptions", "-std=gnu++11", "-Wno-write-strings"]
    files = []
    for d in ("source", "source/utils", "source/utils/preprocessor"):
        files += sorted((tree / d).glob("*.c")) + sorted((tree / d).glob("*.cpp"))

    def build(f):
        obj = obj_dir / (f.relative_to(tree).as_posix().replace("/", "_") + ".o")
        cpp = f.suffix == ".cpp"
        cmd = [cxx if cpp else cc] + (cxxflags if cpp else cflags) + ["-I" + str(f.parent), "-c",
               str(f), "-o", str(obj)]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError(f"{f.name}:\n{r.stderr[-3000:]}")
        return obj

    with ThreadPoolExecutor(a.jobs) as pool:
        objs = list(pool.map(build, files))
    OUT.mkdir(parents=True, exist_ok=True)
    lib = OUT / "libvitaGL.a"
    if lib.exists():
        lib.unlink()
    subprocess.check_call([ar, "-rc", str(lib)] + [str(o) for o in objs])
    shutil.copy2(src / "source" / "vitaGL.h", OUT / "vitaGL.h")

    shark = a.shark.resolve()
    obj = obj_dir / "vitashark.o"
    subprocess.check_call([cc, "-g", "-Wl,-q", "-O2", "-ffast-math", "-mtune=cortex-a9", "-mfpu=neon",
                           "-ftree-vectorize", "-mfloat-abi=softfp", "-c", str(shark / "source" / "vitashark.c"),
                           "-o", str(obj)])
    slib = OUT / "libvitashark.a"
    if slib.exists():
        slib.unlink()
    subprocess.check_call([ar, "-rc", str(slib), str(obj)])
    shutil.copy2(shark / "source" / "vitashark.h", OUT / "vitashark.h")

    (OUT / "BUILD_INFO.txt").write_text(
        f"vitaGL {git_hash(src)} built by tools/build_vitagl.py with {' '.join(DEFINES)}\n"
        f"Patched (see {'PATCHES_GPUPROF' if a.variant == 'gpuprof' else 'PATCHES'} in the script): "
        f"{', '.join(patches)}\n"
        f"vitaShaRK {git_hash(shark)} built alongside it.\n"
        "Licenses: vitaGL LGPL-3.0 (COPYING, COPYING.LESSER in its repository); vitaShaRK see its LICENSE.\n")
    shutil.rmtree(obj_dir, ignore_errors=True)
    print(f"{len(objs)} objects -> {lib}")


if __name__ == "__main__":
    main()
