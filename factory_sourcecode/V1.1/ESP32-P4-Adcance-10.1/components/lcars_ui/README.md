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

## Tabs (bound to Home Assistant)

The tabs mirror the HA "Overview" dashboard views. Every value is live.

| # | Tab | Contents | HA view |
|---|-----|----------|---------|
| 1 | OPS | Alert condition, house load (Zigbee outlets), outside temp / humidity, status of HA link, Z2M bridge, water leak, fuses, WLED and ESPHome; Christmas / Zigbee main / porch / garage controls | Home, Bridge Console |
| 2 | ZIGBEE | 15 Zigbee2MQTT devices on an LQI scope (rings: routers, bulbs, end devices) and LQI bars; permit join, bridge state | Z2M Diagnostics |
| 3 | HOLIDAY | Christmas lighting, auto schedule (dusk to 20:30), ALL DARK (two-tap), 6 WLED (on/off, brightness, preset), 5 ESPHome relay nodes | Holiday Ops |
| 4 | REPLICATOR | Kobra S1 progress, job, layers, time; nozzle / bed temps with 5-min chart; printer power; pause / resume / cancel (two-tap); ACE Pro slots; gantry jog and homing | Replicator Bay |
| 5 | SYSTEM | Backlight, heap / PSRAM / battery bars, HA link diagnostics, alert mode (green / yellow / red / blue / gray / black) | - |

Removed from the original prototype because HA has nothing behind them:
room climate tiles, CO2 / PM2.5 / pressure, climate / security / scene
controls, and the made-up mesh devices.

## Home Assistant link

* `lcars_ha_model.c` lists every value as one Jinja expression. The device
  opens the HA WebSocket API (`/api/websocket`) and subscribes once with
  `render_template`; HA pushes the whole set again whenever any of the
  entities changes, so updates land within a second.
* Controls send `call_service` over the same socket (about 60-80 ms round
  trip). The tap shows at once and the pushed state confirms it.
* The link pings every 10 s and reconnects if nothing arrives for 30 s.
* Wi-Fi runs on the ESP32-C6 through esp_hosted. With an empty SSID the
  network the C6 remembers is used. Modem sleep is off: with it on the C6
  held incoming frames for seconds.
* Credentials: copy `port/lcars_secrets.example.h` to `port/lcars_secrets.h`
  (git-ignored) and set `LCARS_HA_TOKEN` (HA profile -> Security ->
  Long-lived access tokens). SYSTEM shows the link state.
* Red Alert follows `input_select.lcards_alert_mode`, so the panel and the
  LCARdS dashboard share one alert condition.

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
