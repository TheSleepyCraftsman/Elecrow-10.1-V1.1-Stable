/*
 * lcars_ha.h over ESPHome's native API.
 *
 * Values: Home Assistant renders every LCARS_HA_EXPR into one attribute of a
 * template sensor (default sensor.lcars_panel_feed, attribute "payload"),
 * joined with U+241E. The panel subscribes to that attribute; HA pushes it
 * whenever any referenced entity changes. Generate the template with
 *   lcars_sim --ha-template lcars_feed.j2
 *
 * Actions: lcars_ha_service() becomes a homeassistant.action call. The device
 * must be allowed to perform actions (ESPHome integration options in HA).
 *
 * Everything runs on the ESPHome main loop, which also runs LVGL, so no locks.
 */
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/api/api_server.h"
#include "esphome/components/json/json_util.h"
#include "esphome/components/network/ip_address.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

extern "C" {
#include "lcars_ha.h"
}

namespace esphome::lcars {

static const char *const TAG = "lcars.ha";
static const char SEP[] = "\xE2\x90\x9E";  // U+241E
static constexpr size_t VAL_LEN = 96;

static char (*s_val)[VAL_LEN] = nullptr;
static bool s_have[HK_COUNT];
static uint32_t s_gen = 0;
static uint32_t s_feeds = 0, s_bad = 0, s_calls = 0, s_call_err = 0;
static uint32_t s_last_feed_ms = 0;

static void apply_feed(StringRef text) {
  std::string buf(text.c_str(), text.size());
  size_t pos = 0;
  int k = 0;
  while (k < HK_COUNT) {
    size_t sep = buf.find(SEP, pos);
    size_t end = sep == std::string::npos ? buf.size() : sep;
    size_t b = pos, e = end;
    while (b < e && (buf[b] == ' ' || buf[b] == '\n'))
      b++;
    while (e > b && (buf[e - 1] == ' ' || buf[e - 1] == '\n'))
      e--;
    size_t n = std::min(e - b, VAL_LEN - 1);
    memcpy(s_val[k], buf.data() + b, n);
    s_val[k][n] = 0;
    s_have[k] = true;
    k++;
    if (sep == std::string::npos)
      break;
    pos = sep + sizeof(SEP) - 1;
  }
  if (k == HK_COUNT) {
    s_feeds++;
  } else {
    s_bad++;
    ESP_LOGW(TAG, "feed had %d of %d values (%u bytes)", k, HK_COUNT, (unsigned) text.size());
  }
  s_last_feed_ms = millis();
  s_gen++;
}

void lcars_ha_esphome_start(const std::string &entity, const std::string &attribute) {
  s_val = static_cast<char (*)[VAL_LEN]>(calloc(HK_COUNT, VAL_LEN));
  if (s_val == nullptr || api::global_api_server == nullptr) {
    ESP_LOGE(TAG, "cannot start: %s", s_val == nullptr ? "no memory" : "no API server");
    return;
  }
  api::global_api_server->subscribe_home_assistant_state(entity, attribute, apply_feed);
  ESP_LOGI(TAG, "subscribed to %s[%s]", entity.c_str(), attribute.c_str());
}

}  // namespace esphome::lcars

using namespace esphome;
using namespace esphome::lcars;

extern "C" bool lcars_ha_value(lcars_ha_key_t key, char *buf, size_t n) {
  if (n)
    buf[0] = 0;
  if (s_val == nullptr || key >= HK_COUNT || !s_have[key])
    return false;
  if (n) {
    strncpy(buf, s_val[key], n - 1);
    buf[n - 1] = 0;
  }
  return true;
}

extern "C" uint32_t lcars_ha_generation(void) { return s_gen; }

extern "C" void lcars_ha_service(const char *domain, const char *service, const char *entity_ids,
                                 const char *extra_json) {
  if (api::global_api_server == nullptr || !api::global_api_server->is_connected()) {
    s_call_err++;
    ESP_LOGW(TAG, "tap %s.%s dropped: HA not connected", domain, service);
    return;
  }
  // Keep every string alive until the request is sent.
  std::string svc = std::string(domain) + "." + service;
  std::vector<std::pair<std::string, std::string>> data, tmpl;
  if (entity_ids != nullptr && entity_ids[0])
    data.emplace_back("entity_id", entity_ids);
  if (extra_json != nullptr && extra_json[0]) {
    std::string obj = std::string("{") + extra_json + "}";
    json::parse_json(obj, [&](JsonObject root) -> bool {
      for (JsonPair kv : root) {
        JsonVariant v = kv.value();
        if (v.is<const char *>()) {
          data.emplace_back(kv.key().c_str(), v.as<const char *>());
        } else {
          // numbers / bools: send as a template so HA gets the native type
          std::string raw;
          serializeJson(v, raw);
          tmpl.emplace_back(kv.key().c_str(), raw);
        }
      }
      return true;
    });
  }
  api::HomeassistantActionRequest req;
  req.service = ProgmemStringRef(StringRef(svc));
  req.data.init(data.size());
  for (auto &p : data) {
    auto &m = req.data.emplace_back();
    m.key = ProgmemStringRef(StringRef(p.first));
    m.value = ProgmemStringRef(StringRef(p.second));
  }
  req.data_template.init(tmpl.size());
  for (auto &p : tmpl) {
    auto &m = req.data_template.emplace_back();
    m.key = ProgmemStringRef(StringRef(p.first));
    m.value = ProgmemStringRef(StringRef(p.second));
  }
  api::global_api_server->send_homeassistant_action(req);
  s_calls++;
  ESP_LOGI(TAG, "tap: %s %s", svc.c_str(), entity_ids ? entity_ids : "");
}

extern "C" void lcars_ha_get_stat(lcars_ha_stat_t *out) {
  memset(out, 0, sizeof *out);
  snprintf(out->transport, sizeof out->transport, "ESPHOME API");
  auto *w = wifi::global_wifi_component;
  bool wifi_up = w != nullptr && w->is_connected();
  bool api_up = api::global_api_server != nullptr && api::global_api_server->is_connected();
  if (!wifi_up)
    out->link = HA_LINK_WIFI_DOWN;
  else if (!api_up || s_feeds == 0)
    out->link = HA_LINK_CONNECTING;
  else
    out->link = HA_LINK_OK;
  if (wifi_up) {
    out->rssi = w->wifi_rssi();
    char ssid[wifi::SSID_BUFFER_SIZE];
    snprintf(out->ssid, sizeof out->ssid, "%s", w->wifi_ssid_to(ssid));
    for (auto &ip : w->wifi_sta_ip_addresses()) {
      if (ip.is_ip4()) {
        char b[network::IP_ADDRESS_BUFFER_SIZE];
        snprintf(out->ip, sizeof out->ip, "%s", ip.str_to(b));
        break;
      }
    }
  }
  out->polls_ok = s_feeds;
  out->polls_err = s_bad;
  out->calls_ok = s_calls;
  out->calls_err = s_call_err;
  out->last_ms = s_last_feed_ms ? millis() - s_last_feed_ms : 0;  // age of the last feed
  out->http_status = api_up ? 200 : 0;
}
