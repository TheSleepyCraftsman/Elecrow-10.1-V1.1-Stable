/*
 * ha_sim.c - lcars_ha.h transport for the desktop simulator.
 * Serves a snapshot of the real Home Assistant values (captured
 * 2026-12-12) and applies on/off and option service calls to it locally,
 * so every control can be exercised without a network.
 */
#include "lcars_ha.h"

#include <stdio.h>
#include <string.h>

static const char *const SNAP[HK_COUNT] = {
    "green_alert", "off", "on", "0/4", "partlycloudy", "72", "58", "\xC2\xB0" "F", "Wolf 359", "0",
    "0/6", "1/5", "off", "off", "on", "on", "on", "on", "on",
    "off", "148", "156", "255", "192", "255", "255", "236", "164", "160", "255", "92", "255", "156", "255", "255",
    "on", "17:55",
    "unavailable", "0", "unavailable", "unavailable", "0", "unavailable", "unavailable", "0", "unavailable",
    "unavailable", "0", "unavailable", "unavailable", "0", "unavailable", "unavailable", "0", "unavailable",
    "unavailable", "unavailable", "unavailable", "off", "unavailable", "0.0", "unavailable",
    "available", "finished", "c14-drip-hood-vertical-50mm_plate_1(1)", "100", "32.0", "32.0", "32.0", "32.0",
    "0", "98", "398", "400", "off", "1", "PLA", "PETG", "PLA High Speed", "PLA", "77.0",
    "15/15",
    "106", "96", "91", "80",
};

static char s_val[HK_COUNT][64];
static bool s_init;
static uint32_t s_gen = 1;
static lcars_ha_stat_t s_stat = { HA_LINK_OK, -52, "10.0.1.99", "SIMULATOR", 1, 0, 0, 0, 12, 200 };

static void init(void)
{
    if (s_init) return;
    s_init = true;
    for (int i = 0; i < HK_COUNT; i++) snprintf(s_val[i], sizeof s_val[i], "%s", SNAP[i] ? SNAP[i] : "");
}

bool lcars_ha_value(lcars_ha_key_t key, char *buf, size_t n)
{
    init();
    if (key >= HK_COUNT) return false;
    snprintf(buf, n, "%s", s_val[key]);
    return true;
}

uint32_t lcars_ha_generation(void)
{
    return s_gen;
}

void lcars_ha_get_stat(lcars_ha_stat_t *out)
{
    s_stat.polls_ok++;
    *out = s_stat;
    snprintf(out->transport, sizeof out->transport, "SIMULATOR");
}

/* key whose expression mentions `entity` as states('<entity>') */
static int key_for(const char *entity, size_t len)
{
    char pat[160];
    snprintf(pat, sizeof pat, "states('%.*s')", (int)len, entity);
    for (int k = 0; k < HK_COUNT; k++)
        if (LCARS_HA_EXPR[k] && strcmp(LCARS_HA_EXPR[k], pat) == 0) return k;
    return -1;
}

void lcars_ha_service(const char *domain, const char *service, const char *entity_ids, const char *extra_json)
{
    init();
    printf("[ha_sim] %s.%s %s %s\n", domain, service, entity_ids ? entity_ids : "", extra_json ? extra_json : "");
    s_stat.calls_ok++;
    const char *p = entity_ids ? entity_ids : "";
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        int k = key_for(p, n);
        if (k >= 0 && strcmp(s_val[k], "unavailable") != 0) {
            if (!strcmp(service, "turn_on")) snprintf(s_val[k], sizeof s_val[k], "on");
            else if (!strcmp(service, "turn_off")) snprintf(s_val[k], sizeof s_val[k], "off");
            else if (!strcmp(service, "select_option") && extra_json) {
                const char *o = strstr(extra_json, "\"option\":\"");
                if (o) {
                    o += 10;
                    const char *e = strchr(o, '"');
                    if (e) snprintf(s_val[k], sizeof s_val[k], "%.*s", (int)(e - o), o);
                }
            }
        }
        p += n + (comma ? 1 : 0);
    }
    s_gen++;
}
