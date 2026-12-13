# LCARS console simulator (Windows / Linux / macOS)

Runs the exact firmware UI source (`../components/lcars_ui/lcars_ui.c`
plus its fonts and `lcars_ha_model.c`) on LVGL 8.4.0 in a 1024×600 window:
a plain Win32 window on Windows, SDL2 on Linux / macOS. The mouse acts as
touch. `ha_sim.c` stands in for Home Assistant with a fixed snapshot and
applies service calls locally.

## Windows

Prerequisites: Visual Studio 2022+ or Build Tools with *Desktop development
with C++* (includes CMake), and Git.

```powershell
cd <repo>\factory_sourcecode\V1.1\ESP32-P4-Adcance-10.1
powershell -ExecutionPolicy Bypass -File simulator\build_windows.ps1 -Run
```

This builds `simulator\build\Release\lcars_sim.exe`; no SDL or other
download is needed. A quicker Ninja build from a *Developer PowerShell*:

```powershell
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -S simulator -B simulator\build
cmake --build simulator\build
simulator\build\lcars_sim.exe
```

## Linux / macOS

```sh
sudo apt install libsdl2-dev cmake build-essential   # or: brew install sdl2 cmake
cmake -S simulator -B simulator/build && cmake --build simulator/build -j
./simulator/build/lcars_sim
```

## Using it

| Input | Action |
|-------|--------|
| Mouse click / drag | Touch |
| `1`–`5` | Switch tab |
| `A` | Toggle Red Alert |
| `P` | Save screenshot `lcars_shot_NN.bmp` |
| `Esc` | Quit |
| `--zoom 1.5` | Bigger window (logical resolution stays 1024×600) |
| `--shots DIR` | Headless: render every tab plus Red Alert to `DIR/*.bmp` and exit |

The backlight slider dims the window the way the panel would. Clock comes
from the PC, while battery and heap are simulated in `hal_sim.c`.

## Which LVGL?

The first match wins:
1. `-DLVGL_DIR=<path>`
2. `../managed_components/lvgl__lvgl`: the firmware's own copy, present after
   an `idf.py build`. That makes the simulator bit-for-bit the same LVGL as
   the device.
3. A GitHub fetch of `lvgl v8.4.0`.

`lv_conf.h` here is the stock 8.4.0 template with 16-bit colour (like the
panel), a 1 MB LVGL heap and logging on.
