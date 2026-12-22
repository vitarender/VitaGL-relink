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

Write-Host "Linking redegeneration with:"
Write-Host "  libvitaGL.a    = $VitaGLLib"
Write-Host "  libvitashark.a = $VitaSharkLib"

$cc = Join-Path $env:VITASDK "bin\arm-vita-eabi-gcc.exe"
$linkArgs = @(
    "-Wl,-q",
    "-fsigned-char",
    "-fno-fast-math",
    "-O2",
    "-Wl,-z,nocopyreloc",
    "-Wl,--whole-archive",
    (Join-Path $ScriptDir "libredegeneration_app.a"),
    "-Wl,--no-whole-archive",
    $VitaGLLib,
    $VitaSharkLib,
    "-lSceShaccCgExt",
    "-lmathneon",
    "-ltaihen_stub",
    "-lSceShaccCg_stub",
    "-lstdc++",
    "-lSceKernelDmacMgr_stub",
    "-lSceAppMgr_stub",
    "-lkubridge_stub_weak",
    "-lSceVshBridge_stub",
    "-lpthread",
    "-lz",
    "-lm",
    "-lSceDisplay_stub",
    "-lSceCtrl_stub",
    "-lSceTouch_stub",
    "-lSceAudio_stub",
    "-lSceGxm_stub",
    "-lScePower_stub",
    "-lSceAppUtil_stub",
    "-lSceCommonDialog_stub",
    "-lSceSysmodule_stub",
    "-lSceIofilemgr_stub",
    "-lSceRtc_stub",
    "-lSceAvPlayer_stub",
    "-o",
    (Join-Path $OutDir "redegeneration.elf")
)

& $cc @linkArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$elf  = Join-Path $OutDir "redegeneration.elf"
$velf = Join-Path $OutDir "redegeneration.velf"
$self = Join-Path $OutDir "eboot.bin"

& (Join-Path $env:VITASDK "bin\vita-elf-create.exe") $elf $velf
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& (Join-Path $env:VITASDK "bin\vita-make-fself.exe") -c $velf $self
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Remove-Item -Force -ErrorAction SilentlyContinue $elf, $velf
Write-Host "Done: $self"
