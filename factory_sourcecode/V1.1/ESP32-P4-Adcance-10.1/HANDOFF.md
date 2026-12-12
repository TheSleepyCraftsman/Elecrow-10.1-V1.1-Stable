# HANDOFF — LCARS console for the CrowPanel Advanced 10.1"

Summary of a cloud Claude Code session, for the local session on this PC that
finishes the job. Read this first, then `components/lcars_ui/README.md`.

## Goal

Replace the ESP_Brookesia_Phone launcher in `main/main.cpp` with a full-screen
1024×600 LCARS "Picard / Deep Space" console. The change must be reversible
through a Kconfig flag and live on a new git branch off `master`; leave
`master` untouched. The UI is an interactive static prototype for now. Live
Home Assistant / Zigbee data binding comes later. Only the clock, battery,
heap/PSRAM and backlight are live today.

Hardware / stack: Elecrow CrowPanel Advanced 10.1" (1024×600 IPS touch),
ESP32-P4 + ESP32-C6 (SDIO hosted), STC8 battery MCU, DS3231 RTC,
ESP-IDF v5.5.4, LVGL 8.4.0.
Repo: `C:\ESPProjects\Elecrow-10.1-V1.1-Stable`. Firmware project:
`factory_sourcecode\V1.1\ESP32-P4-Adcance-10.1`. This zip unpacks into that folder.

## What this zip adds (nothing existing is modified)

```
components/lcars_ui/        ESP-IDF component, picked up automatically
  lcars_ui.c                the whole UI, plain LVGL 8.4 C (no IDF/SDL calls)
  include/lcars_ui.h        API: create, show_tab, red alert, data-binding setters
  include/lcars_hal.h       platform seam: time, battery, mem, backlight, uptime
  include/lcars_hal_esp.h   lcars_hal_esp_init(cbs, initial_backlight)
  port/lcars_hal_esp.c      heap_caps + esp_timer + time()/localtime_r
  fonts/                    Antonio Bold 16/20/26/34/56 px (SIL OFL, OFL.txt)
  Kconfig                   CONFIG_LCARS_UI_ENABLE (default y),
                            CONFIG_LCARS_UI_DEFAULT_BACKLIGHT (default 70)
  docs/*.png                rendered screenshots of every tab + Red Alert
  README.md                 main.cpp wiring snippet and device notes
simulator/                  LVGL 8.4.0 + SDL2 desktop simulator
  prebuilt-win64/           lcars_sim.exe + SDL2.dll, ready to run
  build_windows.ps1         VS 2022 build (downloads SDL2 VC package)
  README.md                 build/run instructions and controls
HANDOFF.md                  this file
```

Tabs: 01 OPS (bracketed bays, arc gauges, opposing paired controls),
02 MESH (Zigbee topology + LQI bars), 03 HOLIDAY (3× WLED, 4× ESPHome),
04 SENSORS (room tiles + 24 h chart), 05 SYSTEM (live backlight slider,
vertical telemetry bars, blue-circle / amber-cross D-pad, Red Alert).

## Already verified (in the cloud session)

- Simulator compiles `components/lcars_ui/lcars_ui.c` directly. It built
  warning-free on Linux (gcc 13, `-Wall -Wextra`) and cross-built for Windows
  (MinGW-w64). Every tab was rendered and visually checked; see
  `components/lcars_ui/docs/`.
- `prebuilt-win64/lcars_sim.exe` imports only SDL2.dll, KERNEL32 and msvcrt.
  It was **not** run on Windows, and `build_windows.ps1` was **not** tested.
- ESP-IDF **v5.5.4**, target **esp32p4**: the component (plus a `main.cpp` making
  the same calls as below) built cleanly in a *minimal test project* with
  LVGL 8.4.0, under IDF's `-Werror=all` with 0 warnings.
  `CONFIG_LCARS_UI_*` appeared in sdkconfig.
- **Not verified:** the real firmware build with this project's sdkconfig,
  LVGL config and board code. That is the local session's job.
- The UI uses about 165 KB of LVGL heap (simulator measurement).

## Remaining work (run end to end; stop only if blocked)

1. **Back up the device first.** Find the board's COM port, then run
   `python -m esptool --chip esp32p4 -p COMx read_flash 0 ALL backup\factory_flash.bin`.
   Create `backup\` and add it to `.gitignore`.
2. **Branch.** `git switch -c lcars-ui` from an up-to-date `master`. Don't commit to master.
3. **Unpack.** If not already done, unzip `lcars_console_ui.zip` into the firmware project folder.
4. **Wire `main/main.cpp`** (snippet in `components/lcars_ui/README.md`):
   - `#include "sdkconfig.h"`; under `#if CONFIG_LCARS_UI_ENABLE`, include
     `lcars_ui.h` and `lcars_hal_esp.h`.
   - Wrap the existing ESP_Brookesia_Phone creation in
     `#if CONFIG_LCARS_UI_ENABLE … #else <original code unchanged> #endif`.
   - Find the project's existing battery read (STC8) and backlight setter. Pass
     them as `lcars_hal_esp_cbs_t` callbacks: `get_battery_pct` 0..100 or -1,
     `is_charging` (or nullptr), `set_backlight` 0..100 %. The callbacks run in
     the LVGL task once a second, so return a **cached** battery value with no
     slow I2C in the callback.
   - `lcars_hal_esp_init(&cbs, CONFIG_LCARS_UI_DEFAULT_BACKLIGHT);` then
     `lcars_ui_create(lv_scr_act());` inside the project's LVGL lock
     (e.g. `bsp_display_lock(0)` / `bsp_display_unlock()`).
   - Add `ESP_LOGI("main", "LCARS console started");` after creation.
5. **Check device prerequisites.**
   - DS3231 time must be copied into the system clock (`settimeofday`) and
     `TZ` set; the UI reads `time()`. Before that, the clock shows `--:--:--`.
   - LVGL memory: `CONFIG_LV_MEM_CUSTOM=y`, or
     `CONFIG_LV_MEM_SIZE_KILOBYTES >= 256`.
   - Widgets label/arc/bar/slider/line/chart enabled (LVGL 8.4 defaults).
     No Montserrat font options are needed.
   - If the project uses the managed `lvgl/lvgl` component, `REQUIRES lvgl` in
     `components/lcars_ui/CMakeLists.txt` resolves to it. If the build can't
     find `lvgl`, change it to the component name the project uses.
6. **Build and flash** with ESP-IDF v5.5.4 (look under `C:\Espressif`):
   `idf.py build` until clean, then `idf.py -p COMx flash`.
   If it can't connect, ask the user to hold BOOT, tap RESET, release BOOT.
7. **Verify.** Capture about 30 s of `idf.py -p COMx monitor`. Check there is no
   panic/abort/assert, no LVGL out-of-memory, and the "LCARS console started"
   line is present. The user checks the panel visually.
8. **Commit** on `lcars-ui` (exclude `backup\`, `simulator\build`,
   `simulator\_deps`) and report what was built, flashed and seen in the log.

## Rollback

- Set `CONFIG_LCARS_UI_ENABLE` off (menuconfig → "LCARS console UI"), rebuild
  and flash to restore the Brookesia launcher.
- Or restore the exact original device:
  `python -m esptool --chip esp32p4 -p COMx write_flash 0 backup\factory_flash.bin`.

## Later (not in scope now)

Live data binding through the setters in `lcars_ui.h`
(`lcars_ui_set_zigbee_lqi`, `lcars_ui_set_power_kw`,
`lcars_ui_set_indoor_temp_c`, `lcars_ui_set_humidity_pct`,
`lcars_ui_set_dpad_cb`) from Home Assistant / Zigbee2MQTT. WLED, ESPHome and
sensor tiles still use the static demo tables in `lcars_ui.c`. Call the setters
from the LVGL task or with the LVGL lock held.
