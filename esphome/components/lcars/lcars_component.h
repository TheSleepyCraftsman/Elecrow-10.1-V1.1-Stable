#pragma once

#include <string>

#include "esphome/components/light/light_state.h"
#include "esphome/core/component.h"

namespace esphome::lcars {

class LcarsComponent : public Component {
 public:
  void set_backlight(light::LightState *l) { this->backlight_ = l; }
  void set_feed(const std::string &entity, const std::string &attribute) {
    this->feed_entity_ = entity;
    this->feed_attribute_ = attribute;
  }
  void set_sleep_after(uint32_t ms) { this->sleep_after_ms_ = ms; }
  void set_default_brightness(uint8_t pct) { this->default_brightness_ = pct; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void apply_backlight(uint8_t pct);

 protected:
  void update_sleep_();

  light::LightState *backlight_{nullptr};
  std::string feed_entity_;
  std::string feed_attribute_;
  uint32_t sleep_after_ms_{60000};
  uint8_t default_brightness_{70};
  bool asleep_{false};
  uint32_t last_sleep_check_{0};
};

}  // namespace esphome::lcars
