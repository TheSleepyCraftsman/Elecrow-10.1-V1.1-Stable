#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

namespace esphome::stc8 {

class STC8Battery : public PollingComponent, public i2c::I2CDevice {
 public:
  void set_level_sensor(sensor::Sensor *s) { this->level_sensor_ = s; }
  void set_raw_level_sensor(sensor::Sensor *s) { this->raw_level_sensor_ = s; }
  void set_voltage_sensor(sensor::Sensor *s) { this->voltage_sensor_ = s; }
  void set_charging_sensor(binary_sensor::BinarySensor *s) { this->charging_sensor_ = s; }
  void set_charge_rate(float pct_per_min) { this->charge_rate_ = pct_per_min; }
  void set_charge_inflation(int pts) { this->charge_inflation_ = pts; }

  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  /** Smoothed percentage, -1 until the first good read. */
  int level() const { return this->shown_; }
  bool charging() const { return this->charging_; }
  uint32_t millivolts() const { return this->bat_mv_; }

 protected:
  bool read_info_();
  void smooth_(int raw, bool chg);

  sensor::Sensor *level_sensor_{nullptr};
  sensor::Sensor *raw_level_sensor_{nullptr};
  sensor::Sensor *voltage_sensor_{nullptr};
  binary_sensor::BinarySensor *charging_sensor_{nullptr};
  float charge_rate_{0.7f};
  int charge_inflation_{20};

  uint32_t bat_mv_{0};
  uint8_t raw_level_{0};
  uint8_t state_{0};
  bool charging_{false};

  int shown_{-1};
  bool was_chg_{false};
  int chg_base_{0};
  int64_t chg_start_us_{0};
  int64_t last_drop_us_{0};
};

}  // namespace esphome::stc8
