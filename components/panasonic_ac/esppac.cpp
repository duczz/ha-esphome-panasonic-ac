#include "esppac.h"
#include <cmath>
#include <algorithm>

#include "esphome/core/log.h"

namespace esphome {
namespace panasonic_ac {

static const char *const TAG = "panasonic_ac";

climate::ClimateTraits PanasonicAC::traits() {
  auto traits = climate::ClimateTraits();

  traits.add_feature_flags(
      climate::CLIMATE_SUPPORTS_ACTION |
      climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE
  );

  traits.set_visual_min_temperature(MIN_TEMPERATURE);
  traits.set_visual_max_temperature(MAX_TEMPERATURE);
  traits.set_visual_temperature_step(TEMPERATURE_STEP);

  traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_COOL,
                              climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_FAN_ONLY, climate::CLIMATE_MODE_DRY});

  traits.set_supported_swing_modes({climate::CLIMATE_SWING_OFF, climate::CLIMATE_SWING_BOTH,
                                    climate::CLIMATE_SWING_VERTICAL, climate::CLIMATE_SWING_HORIZONTAL});

  return traits;
}

void PanasonicAC::setup() {
  this->set_supported_custom_fan_modes({"Automatic", "1", "2", "3", "4", "5"});
  this->set_supported_custom_presets({"Normal", "Powerful", "Quiet", "Auto Comfort"});

  // Initialize times
  this->init_time_ = millis();
  this->last_packet_sent_ = millis();

  ESP_LOGI(TAG, "Panasonic AC component v%s starting...", VERSION);
}

void PanasonicAC::loop() {
  read_data();  // Read data from UART (if there is any)
}

void PanasonicAC::read_data() {
  while (available())  // Read while data is available
  {
    if (this->rx_buffer_.size() >= MAX_RX_BUFFER_SIZE) {
      ESP_LOGE(TAG, "Receive buffer overflow, clearing");
      this->rx_buffer_.clear();
      break;
    }

    uint8_t c;
    this->read_byte(&c);  // Store in receive buffer
    this->rx_buffer_.push_back(c);

    this->last_read_ = millis();  // Update lastRead timestamp
  }
}

void PanasonicAC::update_outside_temperature(int8_t raw_temperature) {
  ESP_LOGV(TAG, "Received outside temperature %d", raw_temperature);
  const int temperature = raw_temperature + this->outside_temperature_offset_;

  if (temperature > TEMPERATURE_THRESHOLD || temperature < TEMPERATURE_MINIMUM) {
    ESP_LOGW(TAG, "Received out of range outside temperature: %d", temperature);
    return;
  }

  // Publish every reading, filters from the YAML (throttle, median, ...) need the unchanged ones as well
  if (this->outside_temperature_sensor_ != nullptr) {
    this->outside_temperature_sensor_->publish_state(
        temperature);  // Set current (outside) temperature; no temperature steps
    ESP_LOGV(TAG, "Outside temperature incl. offset: %d", temperature);
  }
}

void PanasonicAC::update_current_temperature(int8_t raw_temperature) {
  ESP_LOGV(TAG, "Received current temperature %d", raw_temperature);
  const int temperature = raw_temperature + this->current_temperature_offset_;

  if (temperature > TEMPERATURE_THRESHOLD || temperature < TEMPERATURE_MINIMUM) {
    ESP_LOGW(TAG, "Received out of range inside temperature: %d", temperature);
    return;
  }

  if (!this->has_valid_external_temperature_sensor())
    this->current_temperature = temperature;

  // Always the AC's own sensor, also while the climate entity uses an external one
  if (this->inside_temperature_sensor_ != nullptr)
    this->inside_temperature_sensor_->publish_state(temperature);

  ESP_LOGV(TAG, "Current temperature incl. offset: %d", temperature);
}

// Convert a setpoint from Home Assistant (incl. offset) to raw protocol units. Limited to what the AC accepts: with an
// offset the result can be outside of that even if the requested setpoint is not.
uint8_t PanasonicAC::target_to_raw_(float target, float min_temperature) const {
  const float temperature = target - this->current_temperature_offset_;
  const float limited = std::max(min_temperature, std::min<float>(temperature, MAX_TEMPERATURE));
  if (limited != temperature) {
    ESP_LOGD(TAG, "Setpoint %.1f °C without offset is out of range, using %.1f °C", temperature, limited);
  }
  return (uint8_t) std::lround(limited / TEMPERATURE_STEP);
}

void PanasonicAC::update_target_temperature(uint8_t raw_value) {
  float temperature = (raw_value * TEMPERATURE_STEP);
  ESP_LOGV(TAG, "Received target temperature %.2f", temperature);

  //Apply offset for displayed value
  temperature += this->current_temperature_offset_;

  if (temperature > TEMPERATURE_THRESHOLD) {
    ESP_LOGW(TAG, "Received out of range target temperature %.2f", temperature);
    return;
  }

  this->target_temperature = temperature;
  ESP_LOGV(TAG, "Target temperature incl. offset: %.2f", temperature);
}

void PanasonicAC::update_swing_horizontal(const StringRef &swing) {
  if (this->horizontal_swing_select_ != nullptr) {
    this->horizontal_swing_state_ = this->horizontal_swing_select_->index_of(swing).value_or(~0UL);

    // A position without an option (eg. "unsupported") can not be published
    if (this->horizontal_swing_select_->has_index(this->horizontal_swing_state_) &&
        this->horizontal_swing_state_ != this->horizontal_swing_select_->active_index().value_or(~0UL)) {
      this->horizontal_swing_select_->publish_state(this->horizontal_swing_state_);  // Set current horizontal swing position
    }
  }
}

void PanasonicAC::update_swing_vertical(const StringRef &swing) {
  if (this->vertical_swing_select_ != nullptr) {
    this->vertical_swing_state_ = this->vertical_swing_select_->index_of(swing).value_or(~0UL);

    // A position without an option (eg. "unsupported") can not be published
    if (this->vertical_swing_select_->has_index(this->vertical_swing_state_) &&
        this->vertical_swing_state_ != this->vertical_swing_select_->active_index().value_or(~0UL)) {
      this->vertical_swing_select_->publish_state(this->vertical_swing_state_);  // Set current vertical swing position
    }
  }
}

void PanasonicAC::update_nanoex(bool nanoex) {
  if (this->nanoex_switch_ != nullptr) {
    this->nanoex_state_ = nanoex;
    this->nanoex_switch_->publish_state(this->nanoex_state_);
  }
}

void PanasonicAC::update_eco(bool eco) {
  if (this->eco_switch_ != nullptr) {
    this->eco_state_ = eco;
    this->eco_switch_->publish_state(this->eco_state_);
  }
}

void PanasonicAC::update_econavi(bool econavi) {
  if (this->econavi_switch_ != nullptr) {
    this->econavi_state_ = econavi;
    this->econavi_switch_->publish_state(this->econavi_state_);
  }
}

void PanasonicAC::update_mild_dry(bool mild_dry) {
  if (this->mild_dry_switch_ != nullptr) {
    this->mild_dry_state_ = mild_dry;
    this->mild_dry_switch_->publish_state(this->mild_dry_state_);
  }
}

void PanasonicAC::update_heat_8_15(bool heat_8_15) {
  if (this->heat_8_15_switch_ != nullptr) {
    this->heat_8_15_state_ = heat_8_15;
    this->heat_8_15_switch_->publish_state(this->heat_8_15_state_);
  }
}

climate::ClimateAction PanasonicAC::determine_action() {
  if (this->mode == climate::CLIMATE_MODE_OFF) {
    return climate::CLIMATE_ACTION_OFF;
  } else if (this->mode == climate::CLIMATE_MODE_FAN_ONLY) {
    return climate::CLIMATE_ACTION_FAN;
  } else if (this->mode == climate::CLIMATE_MODE_DRY) {
    return climate::CLIMATE_ACTION_DRYING;
  }

  // Opt-in (CNT): derive the action from the AC's own compressor state (byte 12) instead of the
  // temperature heuristic. The high nibble of byte 12 encodes the mode; if it does not match the
  // current mode the signal is treated as unreliable (e.g. an untested AC model) and we fall
  // through to the temperature heuristic below.
  if (this->compressor_action_ && this->operation_state_valid_) {
    uint8_t expected_nibble = 0x00;
    bool applicable = true;
    switch (this->mode) {
      case climate::CLIMATE_MODE_COOL: expected_nibble = 0x30; break;
      case climate::CLIMATE_MODE_HEAT: expected_nibble = 0x40; break;
      case climate::CLIMATE_MODE_HEAT_COOL: expected_nibble = 0xF0; break;
      default: applicable = false; break;
    }
    if (applicable && (this->operation_state_ & 0xF0) == expected_nibble) {
      if (this->defrost_active_ || (this->operation_state_ & 0x04) == 0)
        return climate::CLIMATE_ACTION_IDLE;  // compressor idle, or defrosting (not conditioning the room)
      if (this->mode == climate::CLIMATE_MODE_HEAT)
        return climate::CLIMATE_ACTION_HEATING;
      if (this->mode == climate::CLIMATE_MODE_COOL)
        return climate::CLIMATE_ACTION_COOLING;
      return this->current_temperature < this->target_temperature ? climate::CLIMATE_ACTION_HEATING
                                                                   : climate::CLIMATE_ACTION_COOLING;
    }
  }

  if (this->mode == climate::CLIMATE_MODE_HEAT_COOL) {
    if (this->current_temperature > this->target_temperature + TEMPERATURE_TOLERANCE)
      return climate::CLIMATE_ACTION_COOLING;
    if (this->current_temperature < this->target_temperature - TEMPERATURE_TOLERANCE)
      return climate::CLIMATE_ACTION_HEATING;
    return climate::CLIMATE_ACTION_IDLE;
  } else if (this->mode == climate::CLIMATE_MODE_COOL) {
    if (this->current_temperature >= this->target_temperature)
      return climate::CLIMATE_ACTION_COOLING;
    return climate::CLIMATE_ACTION_IDLE;
  } else if (this->mode == climate::CLIMATE_MODE_HEAT) {
    if (this->current_temperature <= this->target_temperature)
      return climate::CLIMATE_ACTION_HEATING;
    return climate::CLIMATE_ACTION_IDLE;
  }
  return climate::CLIMATE_ACTION_IDLE;
}

void PanasonicAC::update_current_power_consumption(int16_t power) {
  // Publish every reading, also an unchanged one: total_daily_energy integrates from one reading to the next, a skipped
  // one makes it count the whole time since the last change with the new value.
  if (this->current_power_consumption_sensor_ != nullptr) {
    this->current_power_consumption_sensor_->publish_state(
        power);  // Set current power consumption
  }
}

void PanasonicAC::update_defrost(bool defrost) {
  if (this->defrost_sensor_ != nullptr) {
    this->defrost_sensor_->publish_state(defrost);
  }
}

void PanasonicAC::update_connection(bool connected) {
  if (this->connection_sensor_ != nullptr)
    this->connection_sensor_->publish_state(connected);
}

void PanasonicAC::dump_common_config_(const char *tag) {
  LOG_CLIMATE("", "Panasonic AC", this);
  ESP_LOGCONFIG(tag, "  Version: %s", VERSION);
  ESP_LOGCONFIG(tag, "  Current temperature offset: %d °C", this->current_temperature_offset_);
  ESP_LOGCONFIG(tag, "  Outside temperature offset: %d °C", this->outside_temperature_offset_);
  LOG_SENSOR("  ", "Inside temperature", this->inside_temperature_sensor_);
  LOG_SENSOR("  ", "Outside temperature", this->outside_temperature_sensor_);
  LOG_SENSOR("  ", "Current power consumption", this->current_power_consumption_sensor_);
  LOG_SENSOR("  ", "External current temperature", this->current_temperature_sensor_);
  LOG_BINARY_SENSOR("  ", "Defrost", this->defrost_sensor_);
  LOG_BINARY_SENSOR("  ", "Connection", this->connection_sensor_);
  LOG_SELECT("  ", "Horizontal swing", this->horizontal_swing_select_);
  LOG_SELECT("  ", "Vertical swing", this->vertical_swing_select_);
  LOG_SWITCH("  ", "nanoeX", this->nanoex_switch_);
  LOG_SWITCH("  ", "Eco", this->eco_switch_);
  LOG_SWITCH("  ", "Econavi", this->econavi_switch_);
  LOG_SWITCH("  ", "Mild dry", this->mild_dry_switch_);
  LOG_SWITCH("  ", "8/15 °C heating", this->heat_8_15_switch_);
}

/*
 * Sensor handling
 */

void PanasonicAC::set_outside_temperature_sensor(sensor::Sensor *outside_temperature_sensor) {
  this->outside_temperature_sensor_ = outside_temperature_sensor;
}

void PanasonicAC::set_outside_temperature_offset(int8_t outside_temperature_offset)
{
  ESP_LOGV(TAG, "Outside temperature offset %d", outside_temperature_offset);
  this->outside_temperature_offset_ = outside_temperature_offset;

  if (this->outside_temperature_offset_number_ != nullptr && this->outside_temperature_offset_number_->state != outside_temperature_offset) {
    this->outside_temperature_offset_number_->publish_state(outside_temperature_offset);
  }

  if (this->outside_temperature_sensor_) {
    ESP_LOGV(TAG, "Corrected outside temperature: %d", (int8_t)this->outside_temperature_sensor_->state + outside_temperature_offset);
  }
}

void PanasonicAC::set_current_temperature_offset(int8_t current_temperature_offset)
{
  ESP_LOGV(TAG, "Current temperature offset %d", current_temperature_offset);
  this->current_temperature_offset_ = current_temperature_offset;

  if (this->current_temperature_offset_number_ != nullptr && this->current_temperature_offset_number_->state != current_temperature_offset) {
    this->current_temperature_offset_number_->publish_state(current_temperature_offset);
  }

  if (this->current_temperature_sensor_) {
    ESP_LOGV(TAG, "Corrected current temperature: %d", (int8_t)this->current_temperature_sensor_->state + current_temperature_offset);
  }
}

void PanasonicAC::set_current_temperature_offset_number(number::Number *current_temperature_offset_number) {
  this->current_temperature_offset_number_ = current_temperature_offset_number;
  this->current_temperature_offset_number_->publish_state(this->current_temperature_offset_);
  this->current_temperature_offset_number_->add_on_state_callback([this](float state) {
    this->set_current_temperature_offset((int8_t)state);
  });
}

void PanasonicAC::set_outside_temperature_offset_number(number::Number *outside_temperature_offset_number) {
  this->outside_temperature_offset_number_ = outside_temperature_offset_number;
  this->outside_temperature_offset_number_->publish_state(this->outside_temperature_offset_);
  this->outside_temperature_offset_number_->add_on_state_callback([this](float state) {
    this->set_outside_temperature_offset((int8_t)state);
  });
}

void PanasonicAC::set_current_temperature_sensor(sensor::Sensor *current_temperature_sensor)
{
  this->current_temperature_sensor_ = current_temperature_sensor;
  this->current_temperature_sensor_->add_on_state_callback([this](float state)
                                                           {
                                                             if (!std::isnan(state)) {
                                                               this->current_temperature = state + this->current_temperature_offset_;
                                                               this->publish_state();
                                                             }
                                                           });
}

void PanasonicAC::set_vertical_swing_select(select::Select *vertical_swing_select) {
  this->vertical_swing_select_ = vertical_swing_select;
  this->vertical_swing_select_->add_on_state_callback([this](size_t index) {
    if (index == this->vertical_swing_state_)
      return;
    this->on_vertical_swing_change(this->vertical_swing_select_->current_option());
  });
}

void PanasonicAC::set_horizontal_swing_select(select::Select *horizontal_swing_select) {
  this->horizontal_swing_select_ = horizontal_swing_select;
  this->horizontal_swing_select_->add_on_state_callback([this](size_t index) {
    if (index == this->horizontal_swing_state_)
      return;
    this->on_horizontal_swing_change(this->horizontal_swing_select_->current_option());
  });
}

void PanasonicAC::set_nanoex_switch(switch_::Switch *nanoex_switch) {
  this->nanoex_switch_ = nanoex_switch;
  this->nanoex_switch_->add_on_state_callback([this](bool state) {
    if (state == this->nanoex_state_)
      return;
    this->on_nanoex_change(state);
  });
}

void PanasonicAC::set_eco_switch(switch_::Switch *eco_switch) {
  this->eco_switch_ = eco_switch;
  this->eco_switch_->add_on_state_callback([this](bool state) {
    if (state == this->eco_state_)
      return;
    this->on_eco_change(state);
  });
}

void PanasonicAC::set_econavi_switch(switch_::Switch *econavi_switch) {
  this->econavi_switch_ = econavi_switch;
  this->econavi_switch_->add_on_state_callback([this](bool state) {
    if (state == this->econavi_state_)
      return;
    this->on_econavi_change(state);
  });
}

void PanasonicAC::set_mild_dry_switch(switch_::Switch *mild_dry_switch) {
  this->mild_dry_switch_ = mild_dry_switch;
  this->mild_dry_switch_->add_on_state_callback([this](bool state) {
    if (state == this->mild_dry_state_)
      return;
    this->on_mild_dry_change(state);
  });
}

void PanasonicAC::set_heat_8_15_switch(switch_::Switch *heat_8_15_switch) {
  this->heat_8_15_switch_ = heat_8_15_switch;
  this->heat_8_15_switch_->add_on_state_callback([this](bool state) {
    if (state == this->heat_8_15_state_)
      return;
    this->on_heat_8_15_change(state);
  });
}

void PanasonicAC::set_current_power_consumption_sensor(sensor::Sensor *current_power_consumption_sensor) {
  this->current_power_consumption_sensor_ = current_power_consumption_sensor;
}

void PanasonicAC::set_inside_temperature_sensor(sensor::Sensor *inside_temperature_sensor) {
  this->inside_temperature_sensor_ = inside_temperature_sensor;
}

void PanasonicAC::set_defrost_sensor(binary_sensor::BinarySensor *defrost_sensor) {
  this->defrost_sensor_ = defrost_sensor;
}

void PanasonicAC::set_connection_sensor(binary_sensor::BinarySensor *connection_sensor) {
  this->connection_sensor_ = connection_sensor;
}

void PanasonicAC::set_compressor_action(bool compressor_action) {
  this->compressor_action_ = compressor_action;
}

bool PanasonicAC::has_valid_external_temperature_sensor() const {
  if (this->current_temperature_sensor_ == nullptr) return false;
  if (!this->current_temperature_sensor_->has_state()) return false;
  if (std::isnan(this->current_temperature_sensor_->state)) return false;
  return true;
}

/*
 * Debugging
 */

void PanasonicAC::log_packet(const std::vector<uint8_t> &data, bool outgoing) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  // Stack buffer instead of format_hex_pretty(): the std::string variant moved to alloc_helpers.h
  // (no longer included via helpers.h since ESPHome 2026.11). Long packets are logged in chunks, a log line is cut
  // off after about 500 characters.
  static const size_t CHUNK = 64;
  char buf[format_hex_pretty_size(CHUNK)];
  for (size_t offset = 0; offset < data.size(); offset += CHUNK) {
    format_hex_pretty_to(buf, sizeof(buf), data.data() + offset, std::min(CHUNK, data.size() - offset));
    if (offset == 0) {
      ESP_LOGV(TAG, "%s: %s", outgoing ? "TX" : "RX", buf);
    } else {
      ESP_LOGV(TAG, "%s +%u: %s", outgoing ? "TX" : "RX", (unsigned) offset, buf);
    }
  }
#else
  (void) data;
  (void) outgoing;
#endif
}

}  // namespace panasonic_ac
}  // namespace esphome
