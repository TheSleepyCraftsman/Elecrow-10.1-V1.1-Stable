/*
 * lcars_ha.h - Home Assistant data seam for the LCARS console.
 *
 * The UI never talks to the network. It reads the latest value of each
 * key below with lcars_ha_value() and asks for actions with
 * lcars_ha_service(). A transport implements the functions marked
 * "transport": port/lcars_ha_esp.c on the device (Wi-Fi + HA REST API),
 * simulator/ha_sim.c on the desktop.
 *
 * Each key maps to one Jinja expression (lcars_ha_model.c). The transport
 * renders all of them in a single POST /api/template per poll, so the
 * device only ever downloads the handful of values it shows.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Value keys ------------------------------------------------------ */
typedef enum {
    /* Ops / bridge */
    HK_ALERT_MODE = 0,  /* input_select.lcards_alert_mode: green_alert ... */
    HK_WATER_LEAK,      /* on / off */
    HK_Z2M_BRIDGE,      /* on = connected */
    HK_FUSES,           /* "blown/reporting" across both telemetry boards */
    HK_WEATHER,         /* condition, e.g. partlycloudy */
    HK_WEATHER_T,       /* outdoor temperature (HA unit) */
    HK_WEATHER_H,       /* outdoor humidity % */
    HK_TEMP_UNIT,       /* e.g. °F */
    HK_CREW,            /* person state (zone name / home / not_home) */
    HK_LOAD_W,          /* summed Zigbee outlet power, W */
    HK_WLED_ONLINE,     /* "online/total" */
    HK_ESPH_ONLINE,     /* "online/total" */
    HK_XMAS,            /* input_boolean.christmas_lighting_on */
    HK_ZB_MAIN,         /* switch.zigbee_main */
    HK_PORCH_A, HK_PORCH_B, HK_GARAGE_A, HK_GARAGE_B, /* Zigbee bulbs */
    HK_GARAGE_OUTLET,   /* switch.zigbee_garage_outlet */

    /* Zigbee mesh */
    HK_PERMIT_JOIN,
    HK_LQI_FIRST,
    HK_LQI_LAST = HK_LQI_FIRST + 14, /* 15 devices, see LCARS_MESH[] */

    /* Holiday */
    HK_SCHEDULE,        /* automation on/off */
    HK_DUSK,            /* next dusk HH:MM */
    HK_WLED_FIRST,      /* 6 x (state, brightness 0-255, preset) */
    HK_WLED_LAST = HK_WLED_FIRST + 6 * 3 - 1,
    HK_ESPH_FIRST,      /* 5 relays */
    HK_ESPH_LAST = HK_ESPH_FIRST + 4,
    HK_TELEM_A_V, HK_TELEM_B_V, /* ingress voltage per telemetry board */

    /* Replicator (Kobra S1) */
    HK_K_STATUS, HK_K_JOB_STATE, HK_K_JOB_NAME, HK_K_PROGRESS,
    HK_K_NOZZLE, HK_K_NOZZLE_T, HK_K_BED, HK_K_BED_T,
    HK_K_REMAIN, HK_K_ELAPSED, HK_K_LAYER, HK_K_LAYERS,
    HK_K_OUTLET,        /* switch.makerspace_l1 (printer power) */
    HK_K_ACE_SLOT,      /* loaded slot number */
    HK_K_ACE_1, HK_K_ACE_2, HK_K_ACE_3, HK_K_ACE_4,
    HK_K_ACE_TEMP,

    HK_Z2M_ONLINE,      /* "online/total" Zigbee devices (linkquality sensors) */
    HK_NTC_A1, HK_NTC_A2, HK_NTC_B1, HK_NTC_B2, /* telemetry board NTCs, whole °F (-999 = none) */
    HK_COUNT
} lcars_ha_key_t;

/* Jinja expression for each key (lcars_ha_model.c). */
extern const char *const LCARS_HA_EXPR[HK_COUNT];

/* ---- Static device tables (lcars_ha_model.c) ------------------------- */
typedef enum { MESH_ROUTER = 1, MESH_BULB, MESH_END } lcars_mesh_kind_t;

typedef struct {
    const char *name;
    uint8_t kind;           /* lcars_mesh_kind_t */
} lcars_mesh_dev_t;
#define LCARS_MESH_DEVS 15
extern const lcars_mesh_dev_t LCARS_MESH[LCARS_MESH_DEVS];

typedef struct {
    const char *name;
    const char *light;      /* light.* entity */
    const char *preset;     /* select.* preset entity */
} lcars_wled_t;
#define LCARS_WLED_COUNT 6
extern const lcars_wled_t LCARS_WLED[LCARS_WLED_COUNT];

typedef struct {
    const char *name;
    const char *entity;     /* switch.* */
} lcars_switch_t;
#define LCARS_ESPH_COUNT 5
extern const lcars_switch_t LCARS_ESPH[LCARS_ESPH_COUNT];

/* Entities the UI commands directly. */
#define HA_E_ALERT_MODE   "input_select.lcards_alert_mode"
#define HA_E_XMAS         "input_boolean.christmas_lighting_on"
#define HA_E_ZB_MAIN      "switch.zigbee_main"
#define HA_E_PORCH        "light.zigbee_porch_light_a,light.zigbee_porch_light_b"
#define HA_E_GARAGE       "light.zigbee_garage_light_a,light.zigbee_garage_light_b"
#define HA_E_GARAGE_OUT   "switch.zigbee_garage_outlet"
#define HA_E_PERMIT_JOIN  "switch.zigbee2mqtt_bridge_permit_join"
#define HA_E_SCHEDULE     "automation.schedule_christmas_lights_dusk_to_8_30_pm"
#define HA_E_K_OUTLET     "switch.makerspace_l1"
#define HA_E_K_BTN(x)     "button.anycubic_kobra_s1_" x

/* ---- Link status ----------------------------------------------------- */
typedef enum {
    HA_LINK_UNCONFIGURED = 0, /* no Wi-Fi credentials or no HA token */
    HA_LINK_WIFI_DOWN,
    HA_LINK_CONNECTING,       /* Wi-Fi up, first poll pending */
    HA_LINK_AUTH_FAILED,      /* HTTP 401 / 403: token rejected */
    HA_LINK_ERROR,            /* HA unreachable or bad response */
    HA_LINK_OK,
} lcars_ha_link_t;

typedef struct {
    lcars_ha_link_t link;
    char transport[16];       /* shown on SYSTEM, e.g. "WEBSOCKET" */
    int rssi;                 /* dBm, 0 = unknown */
    char ip[16];
    char ssid[33];
    uint32_t polls_ok, polls_err, calls_ok, calls_err; /* updates received / bad, commands sent / failed */
    uint32_t last_ms;         /* transport-specific; unused by the UI */
    int http_status;          /* transport-specific; unused by the UI */
} lcars_ha_stat_t;

/* ---- Transport API (all non-blocking, safe from the LVGL task) ------- */

/* Copy the latest value of `key` into buf. Returns false if no value has
 * been received yet (buf is then set to ""). */
bool lcars_ha_value(lcars_ha_key_t key, char *buf, size_t n);

/* Increments every time a poll delivers new values. */
uint32_t lcars_ha_generation(void);

/* Queue a service call: POST /api/services/<domain>/<service> with
 * {"entity_id": entity_ids, <extra_json>}. entity_ids may be a single id
 * or a comma-separated list. extra_json is the inside of an object, e.g.
 * "\"brightness_pct\":40", or NULL. */
void lcars_ha_service(const char *domain, const char *service,
                      const char *entity_ids, const char *extra_json);

void lcars_ha_get_stat(lcars_ha_stat_t *out);

/* ---- Small helpers shared by the UI (lcars_ha_model.c) --------------- */
bool lcars_ha_is_on(lcars_ha_key_t key);          /* state == "on" */
bool lcars_ha_is_avail(lcars_ha_key_t key);       /* not unavailable/unknown/"" */
int lcars_ha_int(lcars_ha_key_t key, int dflt);   /* parse as number, rounded */

#ifdef __cplusplus
}
#endif
