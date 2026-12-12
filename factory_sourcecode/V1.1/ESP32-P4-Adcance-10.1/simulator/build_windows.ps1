# Build (and optionally run) the LCARS simulator on Windows.
#
#   powershell -ExecutionPolicy Bypass -File simulator\build_windows.ps1 -Run
#
# Needs: Visual Studio 2022 (or Build Tools) with "Desktop development with C++"
# (that includes CMake), plus Git on PATH if LVGL has to be fetched.
# Downloads the official SDL2 VC dev package into simulator\_deps the first time.
# LVGL: uses ..\managed_components\lvgl__lvgl (the firmware's own copy) when it
# exists, otherwise fetches lvgl v8.4.0 from GitHub.
param(
    [switch]$Run,
    [switch]$Shots,                 # render all tabs to simulator\screens\*.bmp
    [string]$SdlVersion = "2.30.10"
)
$ErrorActionPreference = "Stop"
$here  = Split-Path -Parent $MyInvocation.MyCommand.Path
$deps  = Join-Path $here "_deps"
$sdl   = Join-Path $deps "SDL2-$SdlVersion"
$build = Join-Path $here "build"

if (-not (Test-Path (Join-Path $sdl "cmake"))) {
    New-Item -ItemType Directory -Force $deps | Out-Null
    $zip = Join-Path $deps "SDL2-devel-$SdlVersion-VC.zip"
    $url = "https://github.com/libsdl-org/SDL/releases/download/release-$SdlVersion/SDL2-devel-$SdlVersion-VC.zip"
    Write-Host "Downloading $url"
    Invoke-WebRequest $url -OutFile $zip
    Expand-Archive $zip -DestinationPath $deps -Force
}

cmake -S $here -B $build -A x64 "-DSDL2_DIR=$sdl\cmake"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
cmake --build $build --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

$exe = Join-Path $build "Release\lcars_sim.exe"
Write-Host "Built $exe"
if ($Shots) {
    $out = Join-Path $here "screens"
    New-Item -ItemType Directory -Force $out | Out-Null
    & $exe --shots $out
}
if ($Run) { & $exe }
