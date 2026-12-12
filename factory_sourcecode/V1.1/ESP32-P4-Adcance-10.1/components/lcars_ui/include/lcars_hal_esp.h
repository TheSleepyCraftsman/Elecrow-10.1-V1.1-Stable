/*
 * lcars_hal_esp.h - wire the LCARS UI to the board's existing drivers.
 *
 * Heap/PSRAM (heap_caps), uptime (esp_timer) and the wall clock (time(),
 * i.e. whatever the firmware already syncs from the DS3231 / SNTP) work
 * out of the box. Battery (STC8 MCU) and backlight are board specific, so
 * main.cpp passes small callbacks to the functions it already has.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int (*get_battery_pct)(void);      /* 0..100, -1 unknown. NULL = not fitted */
    bool (*is_charging)(void);         /* NULL = never charging */
    void (*set_backlight)(uint8_t pct);/* 0..100. NULL = UI keeps value only */
} lcars_hal_esp_cbs_t;

/* Call once before lcars_ui_create(). `cbs` is copied. */
void lcars_hal_esp_init(const lcars_hal_esp_cbs_t *cbs, uint8_t initial_backlight_pct);

/* Start Wi-Fi and the Home Assistant link (port/lcars_ha_esp.c).
 * Credentials come from port/lcars_secrets.h (see lcars_secrets.example.h).
 * Returns an error if Wi-Fi could not be started; the UI then shows the
 * link as unconfigured and keeps working offline. */
#include "esp_err.h"
esp_err_t lcars_ha_esp_start(void);

#ifdef __cplusplus
}
#endif
