#!/usr/bin/env python3
"""Build vitaGL for the port without its splash screen.

The vitasdk-softfp package is built with `make SOFTFP_ABI=1 NO_DEBUG=1`. That
build shows a vitaGL splash screen from a separate thread and ignores
vglSwapBuffers while it is up. On Vita3K the splash never ends, so the
app freezes on its first frames. This script compiles the same sources with
NO_SPLASHSCREEN=1 added (no make needed) and puts libvitaGL.a and vitaGL.h
in third_party/vitagl/, which CMakeLists.txt prefers over the SDK.

vitaGL master also needs vitaShaRK master: pass its checkout with --shark.

Usage: python tools/build_vitagl.py path/to/vitaGL --shark path/to/vitaShaRK [--vitasdk DIR] [--jobs N]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "third_party" / "vitagl"


def git_hash(src):
    try:
        return subprocess.check_output(["git", "-C", str(src), "rev-parse", "--short", "HEAD"], text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src", type=Path, help="vitaGL source checkout")
    ap.add_argument("--vitasdk", default=os.environ.get("VITASDK", ""), help="vitasdk-softfp root")
    ap.add_argument("--shark", type=Path, help="vitaShaRK source checkout (built into libvitashark.a too)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()
    if not a.vitasdk:
        sys.exit("set VITASDK or pass --vitasdk")
    bin_dir = Path(a.vitasdk) / "bin"
    cc, cxx, ar = (str(bin_dir / f"arm-vita-eabi-{t}") for t in ("gcc", "g++", "gcc-ar"))
    src = a.src.resolve()
    # Makefile CFLAGS + SOFTFP_ABI=1 + NO_DEBUG=1 (the package) + NO_SPLASHSCREEN=1
    cflags = ["-g", "-Wl,-q", "-O3", "-ffast-math", "-mtune=cortex-a9", "-mfpu=neon",
              "-Wno-incompatible-pointer-types", "-Wno-stringop-overflow", "-mfp16-format=ieee",
              f'-DVGL_GIT_HASH="{git_hash(src)}"', "-I" + str(src / "source"),
              "-mfloat-abi=softfp", "-DHAVE_SOFTFP_ABI", "-DSKIP_ERROR_HANDLING", "-DSKIP_SPLASHSCREEN",
              # compiled shaders kept on the memory card (src/vita_gl.c gives the folder): without it,
              # every start compiles them again at their first use, seconds of stutter in the first room
              "-DHAVE_SHADER_CACHE",
              # GL_STREAM_DRAW buffers (FNA3D's dynamic vertex and index buffers: SpriteBatch's, the user
              # primitives') from the circular pool vitaGL reserves anyway (32 MiB, a slice per frame in
              # flight), not a new block per re-specification. FNA3D re-specifies the whole buffer on
              # every Discard (192 KiB per SpriteBatch flush, 20-35 a frame) and each old block waited
              # 4 frames to be freed: 15-25 MiB held in levels, and the allocations that then found no
              # memory froze 1-4 s. src/vita_gl.c keeps GL_DYNAMIC_* buffers out (vglSetupScratchMemory).
              "-DHAVE_SCRATCH_MEMORY"]
    cxxflags = cflags + ["-fexceptions", "-std=gnu++11", "-Wno-write-strings"]
    files = []
    for d in ("source", "source/utils", "source/utils/preprocessor"):
        files += sorted((src / d).glob("*.c")) + sorted((src / d).glob("*.cpp"))
    obj_dir = Path(tempfile.mkdtemp(prefix="vitagl_obj_"))

    def build(f):
        obj = obj_dir / (f.relative_to(src).as_posix().replace("/", "_") + ".o")
        cmd = [cxx if f.suffix == ".cpp" else cc] + (cxxflags if f.suffix == ".cpp" else cflags) + ["-c", str(f), "-o", str(obj)]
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
    info = ""
    if a.shark:
        shark = a.shark.resolve()
        obj = obj_dir / "vitashark.o"
        # vitaShaRK's Makefile flags; the softfp SDK makes them softfp
        subprocess.check_call([cc, "-g", "-Wl,-q", "-O2", "-ffast-math", "-mtune=cortex-a9", "-mfpu=neon",
                               "-ftree-vectorize", "-mfloat-abi=softfp", "-c", str(shark / "source" / "vitashark.c"),
                               "-o", str(obj)])
        slib = OUT / "libvitashark.a"
        if slib.exists():
            slib.unlink()
        subprocess.check_call([ar, "-rc", str(slib), str(obj)])
        shutil.copy2(shark / "source" / "vitashark.h", OUT / "vitashark.h")
        info = f"vitaShaRK {git_hash(shark)} built alongside it.\n"
    (OUT / "BUILD_INFO.txt").write_text(
        f"vitaGL {git_hash(src)} built by tools/build_vitagl.py with SOFTFP_ABI=1 NO_DEBUG=1 NO_SPLASHSCREEN=1"
        " HAVE_SHADER_CACHE=1 USE_SCRATCH_MEMORY=1\n"
        + info + "Licenses: vitaGL LGPL-3.0 (COPYING, COPYING.LESSER in its repository); vitaShaRK see its LICENSE.\n")
    shutil.rmtree(obj_dir, ignore_errors=True)
    print(f"{len(objs)} objects -> {lib}")


if __name__ == "__main__":
    main()
