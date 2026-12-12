/*
 * lcars_hal_esp.c - lcars_hal.h for ESP-IDF (ESP32-P4).
 */
#include "lcars_hal.h"
#include "lcars_hal_esp.h"

#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"

static lcars_hal_esp_cbs_t s_cbs;
static uint8_t s_backlight = 70;

void lcars_hal_esp_init(const lcars_hal_esp_cbs_t *cbs, uint8_t initial_backlight_pct)
{
    if (cbs) s_cbs = *cbs;
    else memset(&s_cbs, 0, sizeof s_cbs);
    lcars_hal_set_backlight(initial_backlight_pct);
}

bool lcars_hal_get_time(lcars_time_t *out)
{
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    if (t.tm_year + 1900 < 2024) return false; /* RTC / SNTP not applied yet */
    out->year = t.tm_year + 1900;
    out->month = t.tm_mon + 1;
    out->day = t.tm_mday;
    out->hour = t.tm_hour;
    out->min = t.tm_min;
    out->sec = t.tm_sec;
    out->yday = t.tm_yday;
    return true;
}

int lcars_hal_get_battery_pct(void)
{
    return s_cbs.get_battery_pct ? s_cbs.get_battery_pct() : -1;
}

bool lcars_hal_is_charging(void)
{
    return s_cbs.is_charging ? s_cbs.is_charging() : false;
}

void lcars_hal_get_mem(lcars_mem_t *m)
{
    m->heap_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    m->heap_total = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    m->heap_min_free = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    m->psram_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    m->psram_total = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
}

uint8_t lcars_hal_get_backlight(void)
{
    return s_backlight;
}

void lcars_hal_set_backlight(uint8_t pct)
{
    if (pct > 100) pct = 100;
    s_backlight = pct;
    if (s_cbs.set_backlight) s_cbs.set_backlight(pct);
}

uint32_t lcars_hal_uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000LL);
}

const char *lcars_hal_platform_name(void)
{
    return "ESP32-P4";
}
