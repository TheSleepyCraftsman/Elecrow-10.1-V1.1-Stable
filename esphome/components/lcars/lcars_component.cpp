#include "lcars_component.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "lvgl.h"

extern "C" {
#include "lcars_hal.h"
#include "lcars_hal_esp.h"
#include "lcars_ui.h"
}

namespace esphome::lcars {

static const char *const TAG = "lcars";
static LcarsComponent *s_self = nullptr;

void lcars_ha_esphome_start(const std::string &entity, const std::string &attribute);  // lcars_ha_esphome.cpp

/* ---- lcars_hal callbacks --------------------------------------------- */
static int cb_battery_pct() {
#ifdef USE_LCARS_STC8
  if (s_self != nullptr && s_self->battery() != nullptr)
    return s_self->battery()->level();
#endif
  return -1;  // no battery component: UI shows EXT
}
static bool cb_charging() {
#ifdef USE_LCARS_STC8
  if (s_self != nullptr && s_self->battery() != nullptr)
    return s_self->battery()->charging();
#endif
  return false;
}
static void cb_set_backlight(uint8_t pct) {
  if (s_self != nullptr)
    s_self->apply_backlight(pct);
}

void LcarsComponent::apply_backlight(uint8_t pct) {
  if (this->backlight_ == nullptr)
    return;
  auto call = this->backlight_->make_call();
  call.set_state(pct > 0);
  if (pct > 0)
    call.set_brightness(pct / 100.0f);
  call.set_transition_length(0);
  call.perform();
}

/* ---- Wake shield ------------------------------------------------------
 * While the backlight is off, a transparent full-screen object on the top
 * layer takes the touch, so the tap that wakes the screen cannot also press
 * the button underneath. It removes itself when the finger lifts. */
static lv_obj_t *s_wake_shield = nullptr;

static void wake_shield_cb(lv_event_t *e) {
  lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
    lv_obj_delete_async(s_wake_shield);
    s_wake_shield = nullptr;
  }
}

static void wake_shield_raise() {
  if (s_wake_shield != nullptr)
    return;
  s_wake_shield = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(s_wake_shield);
  lv_obj_set_size(s_wake_shield, LV_PCT(100), LV_PCT(100));
  lv_obj_add_flag(s_wake_shield, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(s_wake_shield, wake_shield_cb, LV_EVENT_ALL, nullptr);
}

/* ---- Component -------------------------------------------------------- */
void LcarsComponent::setup() {
  s_self = this;
  static const lcars_hal_esp_cbs_t cbs = {
      .get_battery_pct = cb_battery_pct,
      .is_charging = cb_charging,
      .set_backlight = cb_set_backlight,
  };
  lcars_hal_esp_init(&cbs, this->default_brightness_);

  lv_obj_t *scr = lv_obj_create(nullptr);
  lcars_ui_create(scr);
  lv_screen_load(scr);
  ESP_LOGI(TAG, "LCARS console started");

  lcars_ha_esphome_start(this->feed_entity_, this->feed_attribute_);
}

void LcarsComponent::update_sleep_() {
  uint32_t idle = lv_display_get_inactive_time(nullptr);
  if (!this->asleep_ && idle >= this->sleep_after_ms_) {
    this->asleep_ = true;
    wake_shield_raise();
    this->apply_backlight(0);
    ESP_LOGI(TAG, "screen sleep");
  } else if (this->asleep_ && idle < this->sleep_after_ms_) {
    this->asleep_ = false;
    this->apply_backlight(lcars_hal_get_backlight());
    ESP_LOGI(TAG, "screen wake: input %u ms ago, up %u s", (unsigned) idle, (unsigned) (millis() / 1000));
  }
}

void LcarsComponent::loop() {
  uint32_t now = millis();
  if (now - this->last_sleep_check_ >= 200) {
    this->last_sleep_check_ = now;
    this->update_sleep_();
  }
}

void LcarsComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "LCARS console:\n"
                "  Feed: %s [%s]\n"
                "  Sleep after: %u ms",
                this->feed_entity_.c_str(), this->feed_attribute_.c_str(), (unsigned) this->sleep_after_ms_);
}

}  // namespace esphome::lcars
