/*
 * Copy this file to lcars_secrets.h (same folder) and fill it in.
 * lcars_secrets.h is git-ignored; never commit real credentials.
 *
 * LCARS_WIFI_SSID / LCARS_WIFI_PASSWORD: leave "" to reuse the network the
 *   ESP32-C6 already remembers (e.g. one joined from the factory Settings app).
 * LCARS_HA_URL: Home Assistant base URL reachable from the panel.
 * LCARS_HA_TOKEN: a long-lived access token. In Home Assistant open your
 *   profile -> Security -> Long-lived access tokens -> Create token.
 */
#pragma once

#define LCARS_WIFI_SSID     ""
#define LCARS_WIFI_PASSWORD ""
#define LCARS_HA_URL        "http://homeassistant.local:8123"
#define LCARS_HA_TOKEN      ""
