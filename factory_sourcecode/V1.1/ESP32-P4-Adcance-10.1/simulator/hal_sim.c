/*
 * hal_sim.c - lcars_hal.h implementation for the desktop simulator.
 * Clock comes from the host; battery and memory are plausible fakes that
 * move a little so the live readouts visibly update. Backlight is stored
 * and applied by main.c as a brightness modulation of the SDL texture.
 */
#include "lcars_hal.h"

#include <stdlib.h>
#include <time.h>

static uint8_t s_backlight = 70;
static time_t s_start;
static bool s_fixed_time;
static lcars_time_t s_fixed;

/* Used by the --shots mode so screenshots are reproducible. */
void hal_sim_fix_time(int year, int mon, int day, int h, int m, int s, int yday)
{
    s_fixed_time = true;
    s_fixed.year = year; s_fixed.month = mon; s_fixed.day = day;
    s_fixed.hour = h; s_fixed.min = m; s_fixed.sec = s; s_fixed.yday = yday;
}

static uint32_t elapsed(void)
{
    if (!s_start) s_start = time(NULL);
    return s_fixed_time ? 3723u + 86400u : (uint32_t)(time(NULL) - s_start);
}

bool lcars_hal_get_time(lcars_time_t *out)
{
    if (s_fixed_time) { *out = s_fixed; return true; }
    time_t now = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    out->year = tmv.tm_year + 1900;
    out->month = tmv.tm_mon + 1;
    out->day = tmv.tm_mday;
    out->hour = tmv.tm_hour;
    out->min = tmv.tm_min;
    out->sec = tmv.tm_sec;
    out->yday = tmv.tm_yday;
    return true;
}

int lcars_hal_get_battery_pct(void)
{
    /* slow saw-tooth 60..95 % */
    return 95 - (int)((elapsed() / 20) % 36);
}

bool lcars_hal_is_charging(void)
{
    return false;
}

void lcars_hal_get_mem(lcars_mem_t *m)
{
    uint32_t e = elapsed();
    m->heap_total = 512u * 1024u;
    m->heap_free = 318u * 1024u - (e % 7) * 1024u;
    m->heap_min_free = 271u * 1024u;
    m->psram_total = 32u * 1024u * 1024u;
    m->psram_free = 27u * 1024u * 1024u + (e % 5) * 65536u;
}

uint8_t lcars_hal_get_backlight(void)
{
    return s_backlight;
}

void lcars_hal_set_backlight(uint8_t pct)
{
    s_backlight = pct > 100 ? 100 : pct;
}

uint32_t lcars_hal_uptime_s(void)
{
    return elapsed();
}

const char *lcars_hal_platform_name(void)
{
    return "SIMULATOR";
}
