# Build (and optionally run) the LCARS simulator on Windows.
#
#   powershell -ExecutionPolicy Bypass -File simulator\build_windows.ps1 -Run
#
# Needs: Visual Studio 2022+ (or Build Tools) with "Desktop development with
# C++" (that includes CMake). The window is plain Win32, so nothing else is
# downloaded. LVGL: uses ..\managed_components\lvgl__lvgl (the firmware's own
# copy) when it exists, otherwise fetches lvgl v8.4.0 from GitHub.
param(
    [switch]$Run,
    [switch]$Shots                  # render all tabs to simulator\screens\*.bmp
)
$ErrorActionPreference = "Stop"
$here  = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $here "build"

cmake -S $here -B $build -A x64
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
