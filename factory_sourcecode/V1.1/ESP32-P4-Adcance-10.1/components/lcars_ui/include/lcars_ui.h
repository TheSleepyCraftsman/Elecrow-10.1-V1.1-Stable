/*
 * lcars_ui.h - LCARS "Picard / Deep Space" operations console for a
 * 1024x600 LVGL 8.4 display.
 *
 * Usage (with the LVGL lock held):
 *     lcars_ui_create(lv_scr_act());
 *
 * The UI starts a 1 s lv_timer that polls lcars_hal_* for the clock,
 * battery, heap/PSRAM and backlight. Everything else (Zigbee, WLED,
 * ESPHome, sensors) is static demo data for now; the setter functions
 * below are the intended hooks for live Home Assistant / Z2M binding.
 */
#pragma once

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LCARS_HOR_RES 1024
#define LCARS_VER_RES 600

typedef enum {
    LCARS_TAB_OPS = 0,
    LCARS_TAB_MESH,
    LCARS_TAB_HOLIDAY,
    LCARS_TAB_SENSORS,
    LCARS_TAB_SYSTEM,
    LCARS_TAB_COUNT
} lcars_tab_t;

/* Build the whole console on `parent` (normally lv_scr_act()). */
void lcars_ui_create(lv_obj_t *parent);

/* Switch the visible tab (same as touching the sidebar button). */
void lcars_ui_show_tab(lcars_tab_t tab);

/* Red Alert on/off (same as the System tab button). */
void lcars_ui_set_red_alert(bool on);
bool lcars_ui_get_red_alert(void);

/* Force an immediate refresh of the live (HAL-backed) readouts. */
void lcars_ui_refresh_live(void);

/* ---- Hooks for later live data binding (safe to call any time after
 *      lcars_ui_create, with the LVGL lock held) ---------------------- */

/* Zigbee device by index into the demo table (0..LCARS_MESH_MAX-1). */
#define LCARS_MESH_MAX 12
void lcars_ui_set_zigbee_lqi(int idx, uint8_t lqi);

/* Ops overview gauges. */
void lcars_ui_set_power_kw(float kw);
void lcars_ui_set_indoor_temp_c(float c);
void lcars_ui_set_humidity_pct(int pct);

/* Called when the user presses a D-pad key on the System tab.
 * key: 'U','D','L','R' or 'C' (centre). Optional; may be NULL. */
typedef void (*lcars_dpad_cb_t)(char key);
void lcars_ui_set_dpad_cb(lcars_dpad_cb_t cb);

#ifdef __cplusplus
}
#endif
