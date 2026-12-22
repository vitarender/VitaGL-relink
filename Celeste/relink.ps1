param(
    [string]$VitaGLLib = "",
    [string]$VitaSharkLib = "",
    [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $OutDir) { $OutDir = $ScriptDir }
if (-not $env:VITASDK) { throw "Please set `$env:VITASDK to your vitasdk-softfp installation." }
if (-not $VitaGLLib) { $VitaGLLib = Join-Path $env:VITASDK "arm-vita-eabi\lib\libvitaGL.a" }
if (-not $VitaSharkLib) { $VitaSharkLib = Join-Path $env:VITASDK "arm-vita-eabi\lib\libvitashark.a" }

if (-not (Test-Path $VitaGLLib)) { throw "libvitaGL.a not found at: $VitaGLLib" }
if (-not (Test-Path $VitaSharkLib)) { throw "libvitashark.a not found at: $VitaSharkLib" }

Write-Host "Linking celeste with:"
Write-Host "  libvitaGL.a    = $VitaGLLib"
Write-Host "  libvitashark.a = $VitaSharkLib"

$cc = Join-Path $env:VITASDK "bin\arm-vita-eabi-gcc.exe"
$linkArgs = @(
    "-Wl,-q",
    "-fsigned-char",
    "-fno-fast-math",
    "-fno-short-enums",
    "-O2",
    "-Wl,-z,nocopyreloc",
    "-Wl,--wrap=SDL_GL_GetProcAddress",
    "-Wl,--wrap=vglInitExtended",
    "-Wl,--wrap=FNA3D_CreateEffect",
    "-Wl,--wrap=SDL_GL_SetSwapInterval",
    "-Wl,--wrap=SDL_CreateWindow",
    "-Wl,--wrap=SDL_SetWindowSize",
    "-Wl,--wrap=SDL_GetBasePath",
    "-Wl,--wrap=SDL_GetPrefPath",
    "-Wl,--wrap=FNA3D_CreateTexture2D",
    "-Wl,--wrap=FNA3D_SetTextureData2D",
    "-Wl,--wrap=FNA3D_AddDisposeTexture",
    "-Wl,--wrap=sceCtrlPeekBufferPositive",
    "-Wl,--wrap=sceCtrlPeekBufferPositiveExt2",
    "-Wl,--wrap=SDL_PollEvent",
    "-Wl,--wrap=SDL_GL_SwapWindow",
    "-Wl,--wrap=FNA3D_DrawIndexedPrimitives",
    "-Wl,--wrap=FNA3D_DrawPrimitives",
    "-Wl,--wrap=FNA3D_SetVertexBufferData",
    "-Wl,--wrap=FNA3D_SetIndexBufferData",
    "-Wl,--wrap=FNA3D_ApplyEffect",
    "-Wl,--wrap=FNA3D_SetRenderTargets",
    "-Wl,--wrap=FNA3D_ResolveTarget",
    "-Wl,--wrap=FNA3D_Clear",
    "-Wl,--wrap=FNA3D_SwapBuffers",
    "-Wl,--wrap=FNA3D_GetTextureData2D",
    "-Wl,--wrap=FNA3D_ApplyVertexBufferBindings",
    "-Wl,--wrap=FNA3D_VerifySampler",
    "-Wl,--wrap=FNA3D_SetBlendState",
    "-Wl,--wrap=FNA3D_SetDepthStencilState",
    "-Wl,--wrap=FNA3D_ApplyRasterizerState",
    "-Wl,--no-enum-size-warning",
    "-Wl,--whole-archive",
    (Join-Path $ScriptDir "libceleste_app.a"),
    "-Wl,--no-whole-archive",
    "-Wl,--whole-archive",
    (Join-Path $ScriptDir "deps\libfna3d.a"),
    "-Wl,--no-whole-archive",
    (Join-Path $ScriptDir "deps\libSDL2.a"),
    $VitaGLLib,
    $VitaSharkLib,
    "-lSceShaccCgExt",
    "-lmathneon",
    "-ltaihen_stub",
    "-lSceShaccCg_stub",
    "-lstdc++",
    "-lkubridge_stub_weak",
    "-lSceVshBridge_stub",
    "-lpthread",
    "-lz",
    "-lm",
    "-lSceKernelDmacMgr_stub",
    "-lSceAppMgr_stub",
    "-lSceSysmodule_stub",
    "-lSceIofilemgr_stub",
    "-lSceRtc_stub",
    "-lScePower_stub",
    "-lSceGxm_stub",
    "-lSceDisplay_stub",
    "-lSceCtrl_stub",
    "-lSceTouch_stub",
    "-lSceAudio_stub",
    "-lSceAudioIn_stub",
    "-lSceHid_stub",
    "-lSceMotion_stub",
    "-lSceIme_stub",
    "-lSceAppUtil_stub",
    "-lSceCommonDialog_stub",
    "-lSceNpTrophy_stub",
    "-o",
    (Join-Path $OutDir "celeste.elf")
)

& $cc @linkArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$elf  = Join-Path $OutDir "celeste.elf"
$velf = Join-Path $OutDir "celeste.velf"
$self = Join-Path $OutDir "eboot.bin"

& (Join-Path $env:VITASDK "bin\vita-elf-create.exe") $elf $velf
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& (Join-Path $env:VITASDK "bin\vita-make-fself.exe") -c $velf $self
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Remove-Item -Force -ErrorAction SilentlyContinue $elf, $velf
Write-Host "Done: $self"
