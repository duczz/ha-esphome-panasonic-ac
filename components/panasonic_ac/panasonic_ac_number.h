#pragma once

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/number/number.h"

namespace esphome {
namespace panasonic_ac {

// Offset slider, keeps its value over a reboot. Until it is moved for the first time it has the value from the YAML.
class PanasonicACNumber : public number::Number, public Component {
 public:
  void setup() override {
    this->pref_ = this->make_entity_preference<float>();
    float value;
    if (this->pref_.load(&value) && value >= this->traits.get_min_value() && value <= this->traits.get_max_value())
      this->publish_state(value);
  }

 protected:
  void control(float value) override {
    this->publish_state(value);
    this->pref_.save(&value);
  }

  ESPPreferenceObject pref_;
};

}  // namespace panasonic_ac
}  // namespace esphome
