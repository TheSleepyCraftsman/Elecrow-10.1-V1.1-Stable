#include "stc8_battery.h"

#include "esp_timer.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::stc8 {

static const char *const TAG = "stc8";
static constexpr uint8_t REG_BATTERY = 0x00;
static constexpr size_t INFO_LEN = 12;            // factory Battery_info_t incl. padding
static constexpr int64_t DROP_STEP_US = 15000000;  // on battery: fall at most 1% per 15 s

void STC8Battery::setup() {
  if (!this->read_info_()) {
    ESP_LOGW(TAG, "no answer at 0x%02X", this->address_);
    return;
  }
  this->smooth_(this->raw_level_, this->charging_);
}

/* Factory layout: u32 adc_mV, u32 bat_mV, u8 level, u8 state, u8 led (+pad).
 * The STC8 serves one register per transaction, like the factory BSP reads it. */
bool STC8Battery::read_info_() {
  uint8_t b[INFO_LEN];
  for (size_t i = 0; i < INFO_LEN; i++) {
    if (this->read_register(REG_BATTERY + i, &b[i], 1) != i2c::ERROR_OK)
      return false;
    delay(1);
  }
  this->bat_mv_ = b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32_t) b[7] << 24);
  this->raw_level_ = b[8] > 100 ? 100 : b[8];
  this->state_ = b[9];
  this->charging_ = this->state_ == 1 || this->state_ == 2;
  return this->bat_mv_ != 0;
}

void STC8Battery::smooth_(int raw, bool chg) {
  int64_t now = esp_timer_get_time();
  if (this->shown_ < 0) {  // first reading: nothing better than the chip's figure
    this->shown_ = raw;
    if (chg)
      this->shown_ = raw > this->charge_inflation_ ? raw - this->charge_inflation_ : 0;
  }
  if (chg) {
    // climb from the last on-battery value at a realistic rate, never above the chip, never down
    if (!this->was_chg_) {
      this->chg_base_ = this->shown_;
      this->chg_start_us_ = now;
    }
    int est = this->chg_base_ + (int) ((now - this->chg_start_us_) / 60e6f * this->charge_rate_);
    if (est > raw)
      est = raw;
    if (est > this->shown_)
      this->shown_ = est;
  } else {
    // never rise on battery; ride out the post-unplug overshoot and load dips
    if (this->was_chg_)
      this->last_drop_us_ = now;
    if (raw < this->shown_ && now - this->last_drop_us_ >= DROP_STEP_US) {
      this->shown_--;
      this->last_drop_us_ = now;
    }
  }
  if (chg != this->was_chg_)
    ESP_LOGI(TAG, "%s: showing %d%% (chip %d%%, %u mV)", chg ? "charging" : "on battery", this->shown_, raw,
             (unsigned) this->bat_mv_);
  this->was_chg_ = chg;
  if (this->shown_ > 100)
    this->shown_ = 100;
}

void STC8Battery::update() {
  if (!this->read_info_()) {
    this->status_set_warning();
    return;
  }
  this->status_clear_warning();
  this->smooth_(this->raw_level_, this->charging_);
  {  // trace: one line whenever anything moves
    static int p_raw = -1, p_state = -1, p_shown = -2;
    static uint32_t p_mv = 0;
    int dmv = (int) this->bat_mv_ - (int) p_mv;
    if (this->raw_level_ != p_raw || this->state_ != p_state || this->shown_ != p_shown || dmv > 15 || dmv < -15) {
      ESP_LOGD(TAG, "trace chip %u%% %u mV state %u -> showing %d%%%s", this->raw_level_, (unsigned) this->bat_mv_,
               this->state_, this->shown_, this->charging_ ? "+" : "");
      p_raw = this->raw_level_; p_state = this->state_; p_shown = this->shown_; p_mv = this->bat_mv_;
    }
  }
  if (this->level_sensor_ != nullptr)
    this->level_sensor_->publish_state(this->shown_);
  if (this->raw_level_sensor_ != nullptr)
    this->raw_level_sensor_->publish_state(this->raw_level_);
  if (this->voltage_sensor_ != nullptr)
    this->voltage_sensor_->publish_state(this->bat_mv_ / 1000.0f);
  if (this->charging_sensor_ != nullptr)
    this->charging_sensor_->publish_state(this->charging_);
}

void STC8Battery::dump_config() {
  ESP_LOGCONFIG(TAG, "STC8 battery:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
  ESP_LOGCONFIG(TAG, "  Charge rate: %.2f %%/min, charging inflation: %d", this->charge_rate_,
                this->charge_inflation_);
}

}  // namespace esphome::stc8
