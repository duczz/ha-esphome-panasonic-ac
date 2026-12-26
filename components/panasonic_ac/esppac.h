#pragma once

#include "esphome/components/climate/climate.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

namespace esphome {

namespace panasonic_ac {

static const char *const VERSION = "2.6.7";

static const size_t MAX_RX_BUFFER_SIZE = 1024;  // Maximum receive buffer size to prevent OOM from UART noise.
                                               // Some WLAN units answer the handshake with ~300 bytes.
static const uint8_t READ_TIMEOUT = 20;        // The maximum time to wait before considering a packet complete

static const uint8_t MIN_TEMPERATURE = 16;     // Minimum temperature as reported by Panasonic app
static const uint8_t MAX_TEMPERATURE = 30;     // Maximum temperature as supported by Panasonic app
static const float TEMPERATURE_STEP = 0.5;     // Steps the temperature can be set in
static const float TEMPERATURE_TOLERANCE = 2;  // The tolerance to allow when checking the climate state
static const uint8_t TEMPERATURE_THRESHOLD =
    100;  // Maximum temperature the AC can report before considering the temperature as invalid
static const int8_t TEMPERATURE_MINIMUM = -60;  // Same for the minimum, eg. 0x80 (-128) is a placeholder

enum class CommandType { Normal, Response };

enum class ACType {
  DNSKP11,  // New module (via CN-WLAN)
  CZTACG1   // Old module (via CN-CNT)
};

class PanasonicAC : public Component, public uart::UARTDevice, public climate::Climate {
 public:
  void set_outside_temperature_sensor(sensor::Sensor *outside_temperature_sensor);
  void set_outside_temperature_offset(int8_t outside_temperature_offset);
  void set_vertical_swing_select(select::Select *vertical_swing_select);
  void set_horizontal_swing_select(select::Select *horizontal_swing_select);
  void set_nanoex_switch(switch_::Switch *nanoex_switch);
  void set_eco_switch(switch_::Switch *eco_switch);
  void set_econavi_switch(switch_::Switch *econavi_switch);
  void set_mild_dry_switch(switch_::Switch *mild_dry_switch);
  void set_heat_8_15_switch(switch_::Switch *heat_8_15_switch);
  void set_current_power_consumption_sensor(sensor::Sensor *current_power_consumption_sensor);
  void set_inside_temperature_sensor(sensor::Sensor *inside_temperature_sensor);
  void set_defrost_sensor(binary_sensor::BinarySensor *defrost_sensor);
  void set_connection_sensor(binary_sensor::BinarySensor *connection_sensor);

  void set_current_temperature_offset_number(number::Number *current_temperature_offset_number);
  void set_outside_temperature_offset_number(number::Number *outside_temperature_offset_number);

  void set_current_temperature_sensor(sensor::Sensor *current_temperature_sensor);
  void set_current_temperature_offset(int8_t current_temperature_offset);
  void set_compressor_action(bool compressor_action);

  void setup() override;
  void loop() override;

 protected:
  sensor::Sensor *outside_temperature_sensor_ = nullptr;        // Sensor to store outside temperature from queries
  select::Select *vertical_swing_select_ = nullptr;             // Select to store manual position of vertical swing
  select::Select *horizontal_swing_select_ = nullptr;           // Select to store manual position of horizontal swing
  switch_::Switch *nanoex_switch_ = nullptr;                    // Switch to toggle nanoeX on/off
  switch_::Switch *eco_switch_ = nullptr;                       // Switch to toggle eco mode on/off
  switch_::Switch *econavi_switch_ = nullptr;                   // Switch to toggle econavi mode on/off
  switch_::Switch *mild_dry_switch_ = nullptr;                  // Switch to toggle mild dry mode on/off
  switch_::Switch *heat_8_15_switch_ = nullptr;                 // Switch to toggle 8/15 °C heating on/off
  sensor::Sensor *current_temperature_sensor_ = nullptr;        // Sensor to use for current temperature where AC does not report
  sensor::Sensor *current_power_consumption_sensor_ = nullptr;  // Sensor to store current power consumption from queries
  sensor::Sensor *inside_temperature_sensor_ = nullptr;
  binary_sensor::BinarySensor *defrost_sensor_ = nullptr;
  binary_sensor::BinarySensor *connection_sensor_ = nullptr;  // On while the AC answers
  number::Number *current_temperature_offset_number_ = nullptr;
  number::Number *outside_temperature_offset_number_ = nullptr;

  size_t vertical_swing_state_ = ~0UL;
  size_t horizontal_swing_state_ = ~0UL;

  int8_t current_temperature_offset_ = 0;  // current temperature offset to compensate internal sensor values
  int8_t outside_temperature_offset_ = 0;  // outside temperature offset to compensate internal sensor values
  bool nanoex_state_ = false;    // Stores the state of nanoex to prevent duplicate packets
  bool eco_state_ = false;       // Stores the state of eco to prevent duplicate packets
  bool econavi_state_ = false;       // Stores the state of econavi to prevent duplicate packets
  bool mild_dry_state_ = false;  // Stores the state of mild dry to prevent duplicate packets
  bool heat_8_15_state_ = false;  // Stores the state of 8/15 °C heating to prevent duplicate packets

  bool compressor_action_ = false;      // opt-in: derive climate action from the CNT compressor state (byte 12)
  uint8_t operation_state_ = 0x00;      // CNT byte 12 raw: high nibble = mode, bit 0x04 = compressor running
  bool operation_state_valid_ = false;  // true once a poll response has provided byte 12
  bool defrost_active_ = false;         // true while the AC is defrosting (used to override the action)

  bool waiting_for_response_ = false;  // Set to true if we are waiting for a response

  std::vector<uint8_t> rx_buffer_;

  uint32_t init_time_ = 0;
  uint32_t last_read_ = 0;
  uint32_t last_packet_sent_ = 0;
  uint32_t last_packet_received_ = 0;

  climate::ClimateTraits traits() override;

  void read_data();

  void update_outside_temperature(int8_t temperature);
  void update_current_temperature(int8_t temperature);  // Temperature reported by the AC
  void update_target_temperature(uint8_t raw_value);
  void update_swing_horizontal(const StringRef &swing);
  void update_swing_vertical(const StringRef &swing);
  void update_nanoex(bool nanoex);
  void update_eco(bool eco);
  void update_econavi(bool econavi);
  void update_mild_dry(bool mild_dry);
  void update_heat_8_15(bool heat_8_15);
  void update_current_power_consumption(int16_t power);
  void update_defrost(bool defrost);
  void update_connection(bool connected);
  void dump_common_config_(const char *tag);
  bool has_valid_external_temperature_sensor() const;
  uint8_t target_to_raw_(float target, float min_temperature = MIN_TEMPERATURE) const;

  virtual void on_horizontal_swing_change(const StringRef &swing) = 0;
  virtual void on_vertical_swing_change(const StringRef &swing) = 0;
  virtual void on_nanoex_change(bool nanoex) = 0;
  virtual void on_eco_change(bool eco) = 0;
  virtual void on_econavi_change(bool econavi) = 0;
  virtual void on_mild_dry_change(bool mild_dry) = 0;
  virtual void on_heat_8_15_change(bool heat_8_15) = 0;

  climate::ClimateAction determine_action();

  void log_packet(const std::vector<uint8_t> &data, bool outgoing = false);
};

}  // namespace panasonic_ac
}  // namespace esphome
