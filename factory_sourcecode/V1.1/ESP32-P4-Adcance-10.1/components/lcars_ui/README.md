# lcars_ui — LCARS operations console (1024×600, LVGL 8.4)

Full-screen LCARS "Picard / Deep Space" console that replaces the
ESP_Brookesia_Phone launcher, behind a Kconfig flag. The same `lcars_ui.c`
and fonts are compiled by the desktop simulator in `../../simulator`.

```
components/lcars_ui/
  lcars_ui.c              the whole UI (pure LVGL C, no IDF/SDL calls)
  include/lcars_ui.h      public API: create, show_tab, red alert, data hooks
  include/lcars_hal.h     platform seam (clock, battery, heap, backlight)
  include/lcars_hal_esp.h ESP-IDF HAL init + board callbacks
  port/lcars_hal_esp.c    ESP-IDF HAL (heap_caps, esp_timer, time())
  fonts/lcars_font_*.c    Antonio Bold 16/20/26/34/56 px, 4 bpp (SIL OFL, fonts/OFL.txt)
  Kconfig                 CONFIG_LCARS_UI_ENABLE, CONFIG_LCARS_UI_DEFAULT_BACKLIGHT
```

## Tabs

| # | Tab | Contents |
|---|-----|----------|
| 1 | OPS | Bracketed bays, three arc gauges (load / temp / humidity), condition panel, four opposing paired controls |
| 2 | MESH | Zigbee topology (coordinator → routers → end devices, links coloured by LQI) + LQI bar list; tap a node or row for details |
| 3 | HOLIDAY | Holiday-mode master, schedule, ALL DARK, three WLED controllers (on/off, brightness, effect, colour), four ESPHome nodes |
| 4 | SENSORS | Six room tiles; tap one to plot it against outside on the 24 h chart; pressure / CO2 / PM2.5 |
| 5 | SYSTEM | Live backlight slider + presets, vertical telemetry bars (heap, heap low-water, PSRAM, battery, backlight), blue-circle / amber-cross D-pad with input log, Red Alert |

Live today, through `lcars_hal.h` and refreshed every second: clock and date
(plus a playful stardate), battery, heap / PSRAM, backlight, uptime. Everything
else is static demo data. The setters in `lcars_ui.h`
(`lcars_ui_set_zigbee_lqi`, `lcars_ui_set_power_kw`, ...) are the hooks for
the later Home Assistant / Z2M binding.

## Wiring it into main.cpp

The component is picked up automatically from `components/`. In
`main/main.cpp`, wrap the existing launcher code so that turning
`CONFIG_LCARS_UI_ENABLE` off restores the factory behaviour unchanged:

```cpp
#include "sdkconfig.h"
#if CONFIG_LCARS_UI_ENABLE
#include "lcars_ui.h"
#include "lcars_hal_esp.h"
#endif

// ... existing BSP / display / touch / RTC / battery init stays as it is ...

#if CONFIG_LCARS_UI_ENABLE
    static const lcars_hal_esp_cbs_t lcars_cbs = {
        .get_battery_pct = my_battery_pct,  // wrap the existing STC8 battery read (cached value!)
        .is_charging     = my_is_charging,  // or nullptr
        .set_backlight   = my_set_backlight,// wrap the existing brightness setter, 0..100 %
    };
    lcars_hal_esp_init(&lcars_cbs, CONFIG_LCARS_UI_DEFAULT_BACKLIGHT);
    bsp_display_lock(0);                     // the project's LVGL lock
    lcars_ui_create(lv_scr_act());
    bsp_display_unlock();
#else
    // ... original ESP_Brookesia_Phone creation code, untouched ...
#endif
```

Notes for the device build:

* The callbacks run in the LVGL task once a second. Return a cached battery
  value; don't do a slow I2C transaction there.
* The clock reads `time()` / `localtime_r()`. The firmware must already copy
  the DS3231 time into the system clock (and set `TZ`). Before that has
  happened the clock shows `--:--:--`.
* LVGL heap: the full UI uses about 165 KB of LVGL memory (measured in the
  simulator). With `CONFIG_LV_MEM_CUSTOM=y` (malloc) nothing is needed;
  otherwise `CONFIG_LV_MEM_SIZE_KILOBYTES` must be at least 256.
* No Montserrat sizes need enabling; the UI uses its own fonts.
* Needs the standard widgets: label, arc, bar, slider, line, chart (all on by
  default in LVGL 8.4).
* `idf.py menuconfig` → *LCARS console UI* to switch between LCARS and Brookesia.
