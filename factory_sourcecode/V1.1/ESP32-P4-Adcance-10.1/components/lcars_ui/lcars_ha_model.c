/*
 * lcars_ha_model.c - which Home Assistant data the LCARS console shows.
 *
 * Built from the "Overview" dashboard (views Home, Holiday Ops,
 * Z2M Diagnostics, Replicator Bay, Bridge Console). Each key is one Jinja
 * expression; the transport renders them all in one /api/template call.
 * Pure C, shared by the firmware and the simulator.
 */
#include "lcars_ha.h"

#include <stdlib.h>
#include <string.h>

#define ST(e) "states('" e "')"
#define BRI(e) "state_attr('" e "','brightness')|int(0)"
#define LQI(e) "states('sensor." e "_linkquality')"
#define ONLINE(list) "{% set L=" list " %}{{ L|reject('is_state',['unavailable','unknown'])|list|count }}/{{ L|count }}"

#define FUSE(b, ch) "'binary_sensor.christmas_esphome_telemetry_" b "_" ch "_fuse_blown'"
#define FUSE_LIST "[" FUSE("a", "ch1_cn2") "," FUSE("a", "ch2_cn3") "," FUSE("a", "ch3_cn4") "," FUSE("a", "ch4_cn5") "," \
                      FUSE("b", "ch1_cn2") "," FUSE("b", "ch2_cn3") "," FUSE("b", "ch3_cn4") "," FUSE("b", "ch4_cn5") "]"

#define WLED_LIST "['light.christmas_wled_garage_a','light.christmas_wled_garage_b','light.christmas_wled_overhead_main'," \
                  "'light.christmas_wled_megatree_main','light.christmas_wled_strawberry_main','light.makerspace_vegas_main']"
#define ESPH_LIST "['switch.christmas_esphome_relays_main','switch.christmas_esphome_treerelays_main'," \
                  "'switch.christmas_esphome_remote_a_relay_1','switch.christmas_esphome_remote_c_relay_1'," \
                  "'switch.esphome_web_a86ae8_relay_1']"
#define POWER_LIST "['sensor.zigbee_main_power','sensor.zigbee_outlet_b_power','sensor.zigbee_outlet_c_power'," \
                   "'sensor.zigbee_outlet_d_power','sensor.zigbee_garage_outlet_power']"

/* every Zigbee device on the mesh: its linkquality sensor goes unavailable
 * when Zigbee2MQTT marks the device offline (same order as LCARS_MESH[]) */
#define ZB_LIST "['sensor.0xa4c138199391ffff_linkquality','sensor.0x54ef44100154c3cc_linkquality','sensor.makerspace_linkquality','sensor.0x4ce175b49cef0000_linkquality','sensor.0x4ce175b47e5f0000_linkquality','sensor.0x4ce175535bb30000_linkquality','sensor.0x4ce175b499050000_linkquality','sensor.zigbee_porch_light_a_linkquality','sensor.0xc890a81e9fde0000_linkquality','sensor.0x1c784ba10dfa0000_linkquality','sensor.0x1c784ba12dde0000_linkquality','sensor.quad_button_linkquality','sensor.moisture_sensor_linkquality','sensor.esphome_telemetry_a_linkquality','sensor.0x7c0c5ffffecbeef8_linkquality']"

#define KOBRA(x) "states('sensor.anycubic_kobra_s1_" x "')"

/* Expressions are wrapped in {{ }} by the transport unless they already
 * contain a Jinja block ({% ... %}), in which case they are used as-is. */
const char *const LCARS_HA_EXPR[HK_COUNT] = {
    [HK_ALERT_MODE] = ST("input_select.lcards_alert_mode"),
    [HK_WATER_LEAK] = ST("binary_sensor.zigbee_moisture_sensor_water_leak"),
    [HK_Z2M_BRIDGE] = ST("binary_sensor.zigbee2mqtt_bridge_connection_state"),
    [HK_FUSES] = "{% set L=" FUSE_LIST " %}{{ L|select('is_state','on')|list|count }}/"
                 "{{ L|reject('is_state',['unavailable','unknown'])|list|count }}",
    [HK_WEATHER] = ST("weather.forecast_home"),
    [HK_WEATHER_T] = "state_attr('weather.forecast_home','temperature')",
    [HK_WEATHER_H] = "state_attr('weather.forecast_home','humidity')",
    [HK_TEMP_UNIT] = "state_attr('weather.forecast_home','temperature_unit')",
    [HK_CREW] = ST("person.andrew_read"),
    [HK_LOAD_W] = POWER_LIST "|map('states')|map('float',0)|sum|round(0)|int",
    [HK_WLED_ONLINE] = ONLINE(WLED_LIST),
    [HK_ESPH_ONLINE] = ONLINE(ESPH_LIST),
    [HK_Z2M_ONLINE] = ONLINE(ZB_LIST),
#define NTC(b, n) "states('sensor.christmas_esphome_telemetry_" b "_ntc" n "_temperature')|float(-999)|round(0)|int"
    [HK_NTC_A1] = NTC("a", "1"), [HK_NTC_A2] = NTC("a", "2"),
    [HK_NTC_B1] = NTC("b", "1"), [HK_NTC_B2] = NTC("b", "2"),
    [HK_XMAS] = ST("input_boolean.christmas_lighting_on"),
    [HK_ZB_MAIN] = ST("switch.zigbee_main"),
    [HK_PORCH_A] = ST("light.zigbee_porch_light_a"),
    [HK_PORCH_B] = ST("light.zigbee_porch_light_b"),
    [HK_GARAGE_A] = ST("light.zigbee_garage_light_a"),
    [HK_GARAGE_B] = ST("light.zigbee_garage_light_b"),
    [HK_GARAGE_OUTLET] = ST("switch.zigbee_garage_outlet"),

    [HK_PERMIT_JOIN] = ST("switch.zigbee2mqtt_bridge_permit_join"),
    /* order matches LCARS_MESH[] */
    [HK_LQI_FIRST + 0] = LQI("0xa4c138199391ffff"),
    [HK_LQI_FIRST + 1] = LQI("0x54ef44100154c3cc"),
    [HK_LQI_FIRST + 2] = LQI("makerspace"),
    [HK_LQI_FIRST + 3] = LQI("0x4ce175b49cef0000"),
    [HK_LQI_FIRST + 4] = LQI("0x4ce175b47e5f0000"),
    [HK_LQI_FIRST + 5] = LQI("0x4ce175535bb30000"),
    [HK_LQI_FIRST + 6] = LQI("0x4ce175b499050000"),
    [HK_LQI_FIRST + 7] = LQI("zigbee_porch_light_a"),
    [HK_LQI_FIRST + 8] = LQI("0xc890a81e9fde0000"),
    [HK_LQI_FIRST + 9] = LQI("0x1c784ba10dfa0000"),
    [HK_LQI_FIRST + 10] = LQI("0x1c784ba12dde0000"),
    [HK_LQI_FIRST + 11] = LQI("quad_button"),
    [HK_LQI_FIRST + 12] = LQI("moisture_sensor"),
    [HK_LQI_FIRST + 13] = LQI("esphome_telemetry_a"),
    [HK_LQI_FIRST + 14] = LQI("0x7c0c5ffffecbeef8"),

    [HK_SCHEDULE] = ST("automation.schedule_christmas_lights_dusk_to_8_30_pm"),
    [HK_DUSK] = "as_timestamp(states('sensor.sun_next_dusk'),0)|timestamp_custom('%H:%M')",
    /* WLED: state, brightness, preset - order matches LCARS_WLED[] */
    [HK_WLED_FIRST + 0] = ST("light.christmas_wled_garage_a"),
    [HK_WLED_FIRST + 1] = BRI("light.christmas_wled_garage_a"),
    [HK_WLED_FIRST + 2] = ST("select.christmas_wled_garage_a_preset"),
    [HK_WLED_FIRST + 3] = ST("light.christmas_wled_garage_b"),
    [HK_WLED_FIRST + 4] = BRI("light.christmas_wled_garage_b"),
    [HK_WLED_FIRST + 5] = ST("select.christmas_wled_garage_b_preset"),
    [HK_WLED_FIRST + 6] = ST("light.christmas_wled_overhead_main"),
    [HK_WLED_FIRST + 7] = BRI("light.christmas_wled_overhead_main"),
    [HK_WLED_FIRST + 8] = ST("select.christmas_wled_overhead_preset"),
    [HK_WLED_FIRST + 9] = ST("light.christmas_wled_megatree_main"),
    [HK_WLED_FIRST + 10] = BRI("light.christmas_wled_megatree_main"),
    [HK_WLED_FIRST + 11] = ST("select.christmas_wled_megatree_preset"),
    [HK_WLED_FIRST + 12] = ST("light.christmas_wled_strawberry_main"),
    [HK_WLED_FIRST + 13] = BRI("light.christmas_wled_strawberry_main"),
    [HK_WLED_FIRST + 14] = ST("select.christmas_wled_strawberry_preset"),
    [HK_WLED_FIRST + 15] = ST("light.makerspace_vegas_main"),
    [HK_WLED_FIRST + 16] = BRI("light.makerspace_vegas_main"),
    [HK_WLED_FIRST + 17] = ST("select.makerspace_vegas_preset"),
    /* order matches LCARS_ESPH[] */
    [HK_ESPH_FIRST + 0] = ST("switch.christmas_esphome_relays_main"),
    [HK_ESPH_FIRST + 1] = ST("switch.christmas_esphome_treerelays_main"),
    [HK_ESPH_FIRST + 2] = ST("switch.christmas_esphome_remote_a_relay_1"),
    [HK_ESPH_FIRST + 3] = ST("switch.christmas_esphome_remote_c_relay_1"),
    [HK_ESPH_FIRST + 4] = ST("switch.esphome_web_a86ae8_relay_1"),
    [HK_TELEM_A_V] = ST("sensor.christmas_esphome_telemetry_a_ingress_voltage"),
    [HK_TELEM_B_V] = ST("sensor.christmas_esphome_telemetry_b_ingress_voltage"),

    [HK_K_STATUS] = KOBRA("current_status"),
    [HK_K_JOB_STATE] = KOBRA("job_state"),
    [HK_K_JOB_NAME] = KOBRA("job_name"),
    [HK_K_PROGRESS] = KOBRA("job_progress"),
    [HK_K_NOZZLE] = KOBRA("nozzle_temperature"),
    [HK_K_NOZZLE_T] = KOBRA("target_nozzle_temperature"),
    [HK_K_BED] = KOBRA("hotbed_temperature"),
    [HK_K_BED_T] = KOBRA("target_hotbed_temperature"),
    [HK_K_REMAIN] = KOBRA("job_time_remaining"),
    [HK_K_ELAPSED] = KOBRA("job_time_elapsed"),
    [HK_K_LAYER] = KOBRA("job_current_layer"),
    [HK_K_LAYERS] = KOBRA("job_total_layers"),
    [HK_K_OUTLET] = ST("switch.makerspace_l1"),
    [HK_K_ACE_SLOT] = KOBRA("ace_pro_ace_loaded_slot"),
    [HK_K_ACE_1] = KOBRA("ace_pro_ace_slot_1"),
    [HK_K_ACE_2] = KOBRA("ace_pro_ace_slot_2"),
    [HK_K_ACE_3] = KOBRA("ace_pro_ace_slot_3"),
    [HK_K_ACE_4] = KOBRA("ace_pro_ace_slot_4"),
    [HK_K_ACE_TEMP] = KOBRA("ace_pro_ace_current_temperature"),
};

const lcars_mesh_dev_t LCARS_MESH[LCARS_MESH_DEVS] = {
    { "MAIN", MESH_ROUTER },        { "SWITCH", MESH_ROUTER },
    { "MAKERSPACE", MESH_ROUTER },  { "GARAGE OUTLET", MESH_ROUTER },
    { "OUTLET B", MESH_ROUTER },    { "OUTLET C", MESH_ROUTER },
    { "OUTLET D", MESH_ROUTER },    { "PORCH LIGHT A", MESH_BULB },
    { "PORCH LIGHT B", MESH_BULB }, { "GARAGE LIGHT A", MESH_BULB },
    { "GARAGE LIGHT B", MESH_BULB }, { "QUAD BUTTON", MESH_END },
    { "MOISTURE", MESH_END },       { "TELEMETRY A", MESH_END },
    { "TELEMETRY B", MESH_END },
};

const lcars_wled_t LCARS_WLED[LCARS_WLED_COUNT] = {
    { "GARAGE A", "light.christmas_wled_garage_a", "select.christmas_wled_garage_a_preset" },
    { "GARAGE B", "light.christmas_wled_garage_b", "select.christmas_wled_garage_b_preset" },
    { "OVERHEAD", "light.christmas_wled_overhead_main", "select.christmas_wled_overhead_preset" },
    { "MEGATREE", "light.christmas_wled_megatree_main", "select.christmas_wled_megatree_preset" },
    { "STRAWBERRY", "light.christmas_wled_strawberry_main", "select.christmas_wled_strawberry_preset" },
    { "VEGAS", "light.makerspace_vegas_main", "select.makerspace_vegas_preset" },
};

const lcars_switch_t LCARS_ESPH[LCARS_ESPH_COUNT] = {
    { "2025 RELAYS", "switch.christmas_esphome_relays_main" },
    { "TREE RELAYS", "switch.christmas_esphome_treerelays_main" },
    { "REMOTE A", "switch.christmas_esphome_remote_a_relay_1" },
    { "REMOTE C", "switch.christmas_esphome_remote_c_relay_1" },
    { "ESPHOME 2024", "switch.esphome_web_a86ae8_relay_1" },
};

bool lcars_ha_is_on(lcars_ha_key_t key)
{
    char b[8];
    return lcars_ha_value(key, b, sizeof b) && strcmp(b, "on") == 0;
}

bool lcars_ha_is_avail(lcars_ha_key_t key)
{
    char b[16];
    if (!lcars_ha_value(key, b, sizeof b) || !b[0]) return false;
    return strcmp(b, "unavailable") != 0 && strcmp(b, "unknown") != 0 && strcmp(b, "None") != 0;
}

int lcars_ha_int(lcars_ha_key_t key, int dflt)
{
    char b[24];
    if (!lcars_ha_value(key, b, sizeof b) || !b[0]) return dflt;
    char *end;
    double v = strtod(b, &end);
    if (end == b) return dflt;
    return (int)(v + (v >= 0 ? 0.5 : -0.5));
}
