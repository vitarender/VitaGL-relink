> [!CAUTION]
> **AI / LLM Disclaimer:** This entire repository — including all ports, these relink kits, their packaging/relink scripts, and documentation — was created and assembled with the assistance of AI / LLMs. Every kit listed below has been build-verified to relink into a valid `eboot.bin` using `vitasdk-softfp`; use at your own risk and open an issue if anything fails to link.

# vitaGL / vitaShaRK Relink Kits (LGPL-3.0 Compliance)

This directory provides **LGPL-3.0 relink kits** for all closed-source PlayStation Vita ports that still statically link **[vitaGL](https://github.com/Rinnegatamante/vitaGL)** and **[vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK)** by Rinnegatamante.

Ports that have already been migrated to **VitaRender** (or already publish their full source code) do not link `vitaGL` and are not listed here.

> [!WARNING]
> **Ports not listed here (no longer using `vitaGL`):**
> - **Sonic Riders** *(v1.10+ migrated to VitaRender)*
> - **The Simpsons Arcade** *(migrated to VitaRender — source code already public)*
> - **HYPER DRAGON BALL Z** *(does not use `vitaGL`)*
>
> These ports do not link `vitaGL` in their current releases. Anyone who prefers to migrate them to `vitaGL` will be able to do so as soon as each port's full source code is released.

## Purpose

Under **GNU LGPL v3.0 Section 4(d)(0)**, users of applications statically linked against LGPL-3.0 libraries must be able to relink the application against a modified version of those libraries. Each subfolder below contains:

- Precompiled, debug-stripped application object archive (`lib<app>_app.a`) — application code remains closed source.
- Portable relink scripts (`relink.sh` for Linux/macOS/MSYS2 and `relink.ps1` for Windows PowerShell) to produce a fresh `eboot.bin` using your own `libvitaGL.a` and `libvitashark.a`.
- Complete `vitaGL` patches and build scripts (`vitagl_patches/`) for any port that used a modified `vitaGL` build.
- Exact upstream `vitaGL` / `vitaShaRK` commit hashes and compiler flags in each port's `README.md`.

## Included Ports

| Port | Object Archive | `vitaGL` Variant | Relink Kit |
| :--- | :--- | :--- | :---: |
| **Bioshock** *(Unfinished)* | `libbioshock_app.a` (3139 KiB) | Stock softfp | [Open Kit](Bioshock/) |
| **Celeste** | `libceleste_app.a` (274 KiB) | Yes (`vitagl_patches/`) | [Open Kit](Celeste/) |
| **Dead Rising Mobile** *(Unfinished)* | `libdeadrising_app.a` (2434 KiB) | Stock softfp | [Open Kit](Dead%20Rising%20Mobile/) |
| **Devil May Cry 3** *(Legacy `vitaGL` build)* | `libdmc3_app.a` (46692 KiB) | Stock softfp | [Open Kit](Devil%20May%20Cry%203/) |
| **DJMAX Ray** | `libdjmaxray_app.a` (2279 KiB) | Stock softfp | [Open Kit](DJMAX%20Ray/) |
| **Katana Zero** *(Unfinished)* | `libkatanazero_app.a` (1197 KiB) | Yes (`vitagl_patches/`) | [Open Kit](Katana%20Zero/) |
| **Marvel VS Capcom 2** *(Legacy `vitaGL` build)* | `libmvc2_app.a` (2844 KiB) | Stock softfp | [Open Kit](Marvel%20VS%20Capcom%202/) |
| **Resident Evil Degeneration** | `libredegeneration_app.a` (284 KiB) | Stock softfp | [Open Kit](Resident%20Evil%20Degeneration/) |
| **Resident Evil Mercenaries VS** | `libremercvs_app.a` (2502 KiB) | Stock softfp | [Open Kit](Resident%20Evil%20Mercenaries%20VS/) |
| **Tap Sonic** | `libtapsonic_app.a` (972 KiB) | Stock softfp | [Open Kit](Tap%20Sonic/) |
| **The House of the Dead 2** *(Legacy `vitaGL` build)* | `libhotd2_app_part1..4.a` (147 MiB LTO) | Stock softfp | [Open Kit](The%20House%20of%20the%20Dead%202/) |
| **THE KING OF FIGHTERS-A 2012** | `libkof2012_app.a` (238 KiB) | Stock softfp | [Open Kit](THE%20KING%20OF%20FIGHTERS-A%202012/) |
| **Vita-ngage** *(Unfinished)* | `libngage_vita_app.a` (732 KiB) | Stock softfp | [Open Kit](Vita-ngage/) |

## Requirements

- **[vitasdk-softfp](https://github.com/vitasdk)** (`SOFTFP_ABI=1` toolchain) with `VITASDK` set in your environment.
- Your own compiled soft-float `libvitaGL.a` and `libvitashark.a` (built from [Rinnegatamante/vitaGL](https://github.com/Rinnegatamante/vitaGL) and [Rinnegatamante/vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK)).

## Licenses & Credits

- **vitaGL** and **vitaShaRK** are copyright Rinnegatamante and contributors, licensed under the **GNU Lesser General Public License v3.0 (LGPL-3.0)**.
- Full license texts are included in [`COPYING.LESSER`](COPYING.LESSER) (LGPL-3.0) and [`COPYING`](COPYING) (GPL-3.0).
