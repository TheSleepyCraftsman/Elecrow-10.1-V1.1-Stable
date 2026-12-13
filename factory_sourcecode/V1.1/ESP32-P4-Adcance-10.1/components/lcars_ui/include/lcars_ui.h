/*
 * lcars_ui.h - LCARS "Picard / Deep Space" operations console for a
 * 1024x600 LVGL 8.4 display, bound to Home Assistant.
 *
 * Usage (with the LVGL lock held):
 *     lcars_ui_create(lv_scr_act());
 *
 * The UI starts a 1 s lv_timer that reads lcars_hal_* (clock, battery,
 * heap/PSRAM, backlight) and, whenever the transport delivers new data,
 * the Home Assistant values in lcars_ha.h. Controls send HA service calls
 * through lcars_ha_service(); taps show immediately and are confirmed (or
 * corrected) by the next poll.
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
    LCARS_TAB_OPS = 0,     /* alert condition, house status, primary controls */
    LCARS_TAB_MESH,        /* Zigbee2MQTT devices by LQI, permit join */
    LCARS_TAB_HOLIDAY,     /* Christmas lighting, 6x WLED, 5x ESPHome relays */
    LCARS_TAB_REPLICATOR,  /* Anycubic Kobra S1 printer */
    LCARS_TAB_SYSTEM,      /* backlight, telemetry, HA link, alert mode */
    LCARS_TAB_COUNT
} lcars_tab_t;

/* Build the whole console on `parent` (normally lv_scr_act()). */
void lcars_ui_create(lv_obj_t *parent);

/* Switch the visible tab (same as touching the sidebar button). */
void lcars_ui_show_tab(lcars_tab_t tab);

/* Red Alert on/off: sets the HA alert mode (input_select.lcards_alert_mode)
 * to red_alert / green_alert and updates the visuals immediately. */
void lcars_ui_set_red_alert(bool on);
bool lcars_ui_get_red_alert(void);

/** True while the alert banner is in its hidden flash phase (or no alert). */
bool lcars_ui_alert_banner_hidden(void);

/* Force an immediate refresh of the live readouts. */
void lcars_ui_refresh_live(void);

#ifdef __cplusplus
}
#endif
