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

Write-Host "Linking katanazero with:"
Write-Host "  libvitaGL.a    = $VitaGLLib"
Write-Host "  libvitashark.a = $VitaSharkLib"

$cc = Join-Path $env:VITASDK "bin\arm-vita-eabi-gcc.exe"
$linkArgs = @(
    "-Wl,-q",
    "-Wl,-q,--wrap,memcpy,--allow-multiple-definition,--wrap,memmove,--wrap,memset",
    "-O3",
    "-mfloat-abi=softfp",
    "-Wl,--wrap,sceGxmBeginScene,--wrap,sceGxmEndScene",
    "-Wl,-z,nocopyreloc",
    "-Wl,--whole-archive",
    (Join-Path $ScriptDir "libkatanazero_app.a"),
    "-Wl,--no-whole-archive",
    "-L" + (Join-Path $ScriptDir "deps"),
    "-Wl,--whole-archive",
    "-lpthread",
    "-Wl,--no-whole-archive",
    "-lOpenSLES",
    "-lsndfile",
    "-lopenal",
    "-lm",
    "-lz",
    "-lFLAC",
    "-lvorbis",
    "-lvorbisfile",
    "-lvorbisenc",
    "-logg",
    "-lbz2",
    "-lzstd",
    $VitaGLLib,
    "-lstdc++",
    $VitaSharkLib,
    "-lSceShaccCgExt",
    "-lmathneon",
    "-lmpg123",
    "-lcurl",
    "-lssl",
    "-lcrypto",
    "-ltaihen_stub",
    "-lkubridge_stub",
    "-lSceAppMgr_stub",
    "-lSceAppUtil_stub",
    "-lSceAudio_stub",
    "-lSceAudioIn_stub",
    "-lSceCtrl_stub",
    "-lSceCommonDialog_stub",
    "-lSceDisplay_stub",
    "-lSceKernelDmacMgr_stub",
    "-lSceFios2_stub",
    "-lSceGxm_stub",
    "-lSceMotion_stub",
    "-lSceNet_stub",
    "-lSceRegistryMgr_stub",
    "-lSceShaccCg_stub",
    "-lSceSysmodule_stub",
    "-lScePower_stub",
    "-lSceTouch_stub",
    "-lSceVshBridge_stub",
    "-lSceAvPlayer_stub",
    "-lSceNpTrophy_stub",
    "-o",
    (Join-Path $OutDir "katanazero.elf")
)

& $cc @linkArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$elf  = Join-Path $OutDir "katanazero.elf"
$velf = Join-Path $OutDir "katanazero.velf"
$self = Join-Path $OutDir "eboot.bin"

& (Join-Path $env:VITASDK "bin\vita-elf-create.exe") $elf $velf
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& (Join-Path $env:VITASDK "bin\vita-make-fself.exe") -c $velf $self
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Remove-Item -Force -ErrorAction SilentlyContinue $elf, $velf
Write-Host "Done: $self"
