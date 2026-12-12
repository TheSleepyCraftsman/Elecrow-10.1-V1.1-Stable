/*
 * lcars_hal.h - the only seam between the LCARS UI and the platform.
 *
 * The UI (lcars_ui.c) is pure LVGL 8.4 C and never touches ESP-IDF or SDL
 * directly. Each target provides these functions:
 *   - firmware : lcars_hal_esp.c  (heap_caps, time(), callbacks into the BSP)
 *   - simulator: simulator/hal_sim.c (host clock, fake battery/heap)
 *
 * All functions are called from the LVGL task (with the LVGL lock held),
 * so they must be quick and non-blocking.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int year;   /* e.g. 2026 */
    int month;  /* 1..12 */
    int day;    /* 1..31 */
    int hour;   /* 0..23 */
    int min;    /* 0..59 */
    int sec;    /* 0..59 */
    int yday;   /* 0..365 */
} lcars_time_t;

typedef struct {
    uint32_t heap_free;     /* bytes, internal RAM */
    uint32_t heap_total;
    uint32_t heap_min_free; /* low-water mark */
    uint32_t psram_free;    /* bytes, 0/0 if no PSRAM */
    uint32_t psram_total;
} lcars_mem_t;

/* Wall-clock time. Return false if the clock is not set yet. */
bool lcars_hal_get_time(lcars_time_t *out);

/* Battery state of charge 0..100, or -1 if unknown/not present. */
int lcars_hal_get_battery_pct(void);

/* True while on external power / charging. */
bool lcars_hal_is_charging(void);

/* Heap / PSRAM statistics. */
void lcars_hal_get_mem(lcars_mem_t *out);

/* Backlight brightness 0..100 (percent). */
uint8_t lcars_hal_get_backlight(void);
void lcars_hal_set_backlight(uint8_t pct);

/* Seconds since boot. */
uint32_t lcars_hal_uptime_s(void);

/* Short platform name shown on the System tab, e.g. "ESP32-P4" or "SIMULATOR". */
const char *lcars_hal_platform_name(void);

#ifdef __cplusplus
}
#endif
