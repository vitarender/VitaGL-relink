> [!NOTE]
> **Legacy `vitaGL` release:** Newer builds of **The House of the Dead 2** have been migrated to VitaRender. This relink kit is provided for the earlier `vitaGL`-linked release(s).

# The House of the Dead 2 — vitaGL / vitaShaRK Relink Kit

LGPL-3.0 relink kit for **The House of the Dead 2** (legacy `vitaGL` build). This folder contains the precompiled object archive (`libhotd2_app_part1.a`, `libhotd2_app_part2.a`, `libhotd2_app_part3.a`, `libhotd2_app_part4.a`) and relinking scripts so you can relink the executable (`eboot.bin`) against your own or a modified build of **vitaGL** and **vitaShaRK** without needing the closed-source application code.

## Reference `vitaGL` / `vitaShaRK` Build Info

```text
vitaGL a85cb8d built by tools/build_vitagl.py with SOFTFP_ABI=1 NO_DEBUG=1 NO_SPLASHSCREEN=1
vitaShaRK df24065 built alongside it.
Licenses: vitaGL LGPL-3.0 (COPYING, COPYING.LESSER in its repository); vitaShaRK see its LICENSE.
```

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
