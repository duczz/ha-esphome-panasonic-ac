#include "esppac_wlan.h"
#include "esppac_commands_wlan.h"

#include "esphome/core/log.h"

namespace esphome {
namespace panasonic_ac {
namespace WLAN {

static const char *const TAG = "panasonic_ac.dnskp11";

// Length of the packet at the start of the buffer, taken from its length field: header, counter, 2 type bytes,
// 2 length bytes, the payload and the checksum. 0 if it is not complete yet or has no length field (sync packets,
// noise), these are handled once nothing arrived for READ_TIMEOUT.
static size_t complete_packet_length(const std::vector<uint8_t> &buffer) {
  if (buffer.size() < 6 || (buffer[0] != HEADER && buffer[0] != HEADER_ALT))
    return 0;

  size_t length = 7 + (buffer[4] << 8 | buffer[5]);
  return buffer.size() >= length ? length : 0;
}

void PanasonicACWLAN::setup() {
  PanasonicAC::setup();
  this->set_supported_custom_presets({"Normal", "Powerful", "Quiet"});  // Auto Comfort is only implemented for CN-CNT

  ESP_LOGD(TAG, "Using DNSK-P11 protocol via CN-WLAN");
}

void PanasonicACWLAN::dump_config() {
  this->dump_common_config_(TAG);
  ESP_LOGCONFIG(TAG, "  Protocol: DNSK-P11 (CN-WLAN)");
}

void PanasonicACWLAN::loop() {
  if (this->state_ != ACState::Ready) {
    handle_init_packets();  // Handle initialization packets separate from normal packets

    if (millis() - this->init_time_ > INIT_FAIL_TIMEOUT) {
      // Start over after a pause instead of giving up for good: some units keep answering with sync packets for a
      // while when the ESP restarted in the middle of a session.
      ESP_LOGW(TAG, "Handshake did not finish, starting over");
      this->status_set_warning();
      restart_handshake_();
      return;
    }
  }

  // Read first: bytes that arrived while the loop was busy still belong to the packet being received
  PanasonicAC::read_data();

  while (!this->rx_buffer_.empty()) {
    size_t length = complete_packet_length(this->rx_buffer_);

    if (length == 0) {
      if (millis() - this->last_read_ <= READ_TIMEOUT)
        break;  // Wait for the rest of the packet

      length = this->rx_buffer_.size();  // Nothing arrived for READ_TIMEOUT, handle what we have
    }

    // Packets can arrive back to back, keep what follows this one for the next round
    std::vector<uint8_t> next(this->rx_buffer_.begin() + length, this->rx_buffer_.end());
    this->rx_buffer_.resize(length);
    handle_received_packet();
    this->rx_buffer_ = std::move(next);
  }

  handle_resend();  // Handle packets that need to be resent

  handle_set_queue_();  // Send changes that had to wait for the answer to the previous packet

  handle_poll();  // Handle sending poll packets
}

void PanasonicACWLAN::restart_handshake_() {
  if (this->set_queue_index_ > 0) {
    ESP_LOGW(TAG, "Dropping a command that was not sent yet");
  }
  this->update_connection(false);
  this->state_ = ACState::Initializing;
  this->init_time_ = millis();  // The next handshake starts after INIT_TIMEOUT
  this->transmit_packet_count_ = 0;
  this->receive_packet_count_ = 0;
  this->waiting_for_response_ = false;
  this->poll_now_ = false;
  this->set_queue_index_ = 0;
  this->rx_buffer_.clear();
}

// Answers have the highest bit of the second type byte set, packets the AC starts (reports, pings) do not
static bool is_answer(const std::vector<uint8_t> &packet) { return (packet[3] & 0x80) != 0; }

// An AC that needs longer than RESPONSE_TIMEOUT answers a packet we resent more than once, the later answers can arrive
// when we already wait for the answer to the next packet. Only the counter of the resent packet is excluded instead of
// requiring ours, so a unit that does not return our counter keeps working.
bool PanasonicACWLAN::is_repeated_answer_() {
  return this->previous_was_resent_ && this->rx_buffer_[1] == this->previous_counter_ &&
         this->rx_buffer_[1] != this->last_request_[1];
}

void PanasonicACWLAN::handle_received_packet() {
  log_packet(this->rx_buffer_);

  if (this->rx_buffer_[0] == 0x70 && this->rx_buffer_.size() >= 15) {
    bool defrost = (this->rx_buffer_[14] == 0x02);
    update_defrost(defrost);
    this->rx_buffer_.clear();
    return;
  }

  if (!verify_packet())  // Verify length, header, counter and checksum
    return;

  // We got our response. Once ready only the answer to our packet counts: a report, a ping or a second answer to an
  // older packet does not mean that the AC received this one. 08 is answered with 88, 09 with 89 or C9.
  if (this->state_ != ACState::Ready ||
      (is_answer(this->rx_buffer_) && (this->rx_buffer_[3] & 0x3F) == (this->last_request_[3] & 0x3F) &&
       !is_repeated_answer_()))
    this->waiting_for_response_ = false;
  this->last_packet_received_ = millis();  // Set the time at which we received our last packet

  if (this->state_ == ACState::Ready || this->state_ == ACState::FirstPoll ||
      this->state_ == ACState::HandshakeEnding)  // Parse regular packets
  {
    handle_packet();  // Handle regular packet
  } else              // Parse handshake packets
  {
    handle_handshake_packet();  // Not initialized yet, handle handshake packet
  }

  this->rx_buffer_.clear();  // Reset buffer
}

/*
 * ESPHome control request
 */

void PanasonicACWLAN::control(const climate::ClimateCall &call) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  if (call.get_mode().has_value()) {
    ESP_LOGV(TAG, "Requested mode change");

    switch (*call.get_mode()) {
      case climate::CLIMATE_MODE_COOL:
        set_value(0xB0, 0x42);
        set_value(0x80, 0x30);
        break;
      case climate::CLIMATE_MODE_HEAT:
        set_value(0xB0, 0x43);
        set_value(0x80, 0x30);
        break;
      case climate::CLIMATE_MODE_DRY:
        set_value(0xB0, 0x44);
        set_value(0x80, 0x30);
        break;
      case climate::CLIMATE_MODE_HEAT_COOL:
        set_value(0xB0, 0x41);
        set_value(0x80, 0x30);
        break;
      case climate::CLIMATE_MODE_FAN_ONLY:
        set_value(0xB0, 0x45);
        set_value(0x80, 0x30);
        break;
      case climate::CLIMATE_MODE_OFF:
        set_value(0x80, 0x31);
        break;
      default:
        ESP_LOGV(TAG, "Unsupported mode requested");
        break;
    }

    this->mode =
        *call.get_mode();   // Set mode manually since we won't receive a report from the AC if its the same mode again
    this->action = determine_action();
    this->publish_state();  // Send this state, will get updated once next poll is executed
  }

  if (call.get_target_temperature().has_value()) {
    ESP_LOGV(TAG, "Requested target temp change to %.2f, %.2f including offset", *call.get_target_temperature(), *call.get_target_temperature() - this->current_temperature_offset_);
    set_value(0x31, this->target_to_raw_(*call.get_target_temperature()));
  }

  if (call.has_custom_fan_mode()) {
    ESP_LOGV(TAG, "Requested fan mode change");

    const StringRef fanMode = call.get_custom_fan_mode();

    if (fanMode == "Automatic") {
      set_value(0xB2, 0x41);
      set_value(0xA0, 0x41);
    } else if (fanMode == "1") {
      set_value(0xB2, 0x41);
      set_value(0xA0, 0x32);
    } else if (fanMode == "2") {
      set_value(0xB2, 0x41);
      set_value(0xA0, 0x33);
    } else if (fanMode == "3") {
      set_value(0xB2, 0x41);
      set_value(0xA0, 0x34);
    } else if (fanMode == "4") {
      set_value(0xB2, 0x41);
      set_value(0xA0, 0x35);
    } else if (fanMode == "5") {
      set_value(0xB2, 0x41);
      set_value(0xA0, 0x36);
    } else {
      ESP_LOGV(TAG, "Unsupported fan mode requested");
    }
  }

  if (call.get_swing_mode().has_value()) {
    ESP_LOGV(TAG, "Requested swing mode change");

    switch (*call.get_swing_mode()) {
      case climate::CLIMATE_SWING_BOTH:
        set_value(0xA1, 0x41);
        break;
      case climate::CLIMATE_SWING_OFF:
        set_value(0xA1, 0x42);
        set_value(0xA4, 0x43);
        set_value(0xA5, 0x43);
        set_value(0x35, 0x42);
        break;
      case climate::CLIMATE_SWING_VERTICAL:
        set_value(0xA1, 0x43);
        set_value(0xA5, 0x43);
        break;
      case climate::CLIMATE_SWING_HORIZONTAL:
        set_value(0xA1, 0x44);
        set_value(0xA4, 0x43);
        break;
      default:
        ESP_LOGV(TAG, "Unsupported swing mode requested");
        break;
    }
  }

  if (call.has_custom_preset()) {
    ESP_LOGV(TAG, "Requested preset change");

    const StringRef preset = call.get_custom_preset();

    if (preset == "Normal") {
      set_value(0xB2, 0x41);
      set_value(0x35, 0x42);
      set_value(0x34, 0x42);
    } else if (preset == "Powerful") {
      set_value(0xB2, 0x42);
      set_value(0x35, 0x42);
      set_value(0x34, 0x42);
    } else if (preset == "Quiet") {
      set_value(0xB2, 0x43);
      set_value(0x35, 0x42);
      set_value(0x34, 0x42);
    } else {
      ESP_LOGV(TAG, "Unsupported preset requested");
    }
  }

  send_set_command();
}

/*
 * Loop handling
 */

void PanasonicACWLAN::handle_poll() {
  if (this->state_ != ACState::Ready || this->waiting_for_response_)
    return;

  if (this->poll_now_ || millis() - this->last_packet_sent_ > POLL_INTERVAL) {
    ESP_LOGV(TAG, "Polling AC");
    this->poll_now_ = false;
    send_command(CMD_POLL, sizeof(CMD_POLL));
  }
}

void PanasonicACWLAN::handle_init_packets() {
  if (this->state_ == ACState::Initializing) {
    if (millis() - this->init_time_ > INIT_TIMEOUT)  // Handle handshake initialization
    {
      ESP_LOGD(TAG, "Starting handshake [1/16]");
      send_command(CMD_HANDSHAKE_1,
                   sizeof(CMD_HANDSHAKE_1));  // Send first handshake packet, AC won't send a response
      delay(3);                               // Add small delay to mimic real wifi adapter
      send_command(CMD_HANDSHAKE_2,
                   sizeof(CMD_HANDSHAKE_2));  // Send second handshake packet, AC won't send a response
                                              // but we will trigger a resend

      this->state_ = ACState::Handshake;  // Update state to handshake started
    }
  } else if (this->state_ == ACState::FirstPoll &&
             millis() - this->last_packet_sent_ > FIRST_POLL_TIMEOUT)  // Handle sending first poll
  {
    ESP_LOGD(TAG, "Polling for the first time");
    send_command(CMD_POLL, sizeof(CMD_POLL));

    this->state_ = ACState::HandshakeEnding;
  } else if (this->state_ == ACState::HandshakeEnding &&
             millis() - this->last_packet_sent_ > INIT_END_TIMEOUT)  // Handle last handshake message
  {
    ESP_LOGD(TAG, "Finishing handshake [16/16]");
    send_command(CMD_HANDSHAKE_16, sizeof(CMD_HANDSHAKE_16));

    // State is set to ready in the response to this packet
  }
}

bool PanasonicACWLAN::verify_packet() {
  if (this->rx_buffer_.size() < 5)  // Drop packets that are too short
  {
    ESP_LOGW(TAG, "Dropping invalid packet (length)");
    this->rx_buffer_.clear();  // Reset buffer
    return false;
  }

  if (this->rx_buffer_[0] == 0x66)  // Sync packets are the only packet not starting with 0x5A or 0x3A
  {
    // The AC sends 66 08 00 01 01 F6 when it starts, the original adapter starts the handshake right away. Some
    // units also answer handshake packets with a sync packet while they still hold an older session.
    if (this->state_ == ACState::Initializing) {
      ESP_LOGI(TAG, "Received sync packet, triggering initialization");
      this->init_time_ -= INIT_TIMEOUT;  // Set init time back to trigger a initialization now
    } else if (this->state_ == ACState::Ready) {
      // The AC may have restarted. If it did it does not answer the poll and the handshake is started over.
      ESP_LOGD(TAG, "Received sync packet, checking the connection");
      this->poll_now_ = true;
    } else {
      // Moving init_time_ here would only bring INIT_FAIL_TIMEOUT closer
      ESP_LOGD(TAG, "Received sync packet");
    }
    this->rx_buffer_.clear();  // Reset buffer
    return false;
  }

  if (this->rx_buffer_[0] != HEADER && this->rx_buffer_[0] != HEADER_ALT)  // Check if header matches
  {
    ESP_LOGW(TAG, "Dropping invalid packet (header 0x%02X)", this->rx_buffer_[0]);
    this->rx_buffer_.clear();  // Reset buffer
    return false;
  }

  uint8_t checksum = 0;  // Set checksum to first byte

  for (uint8_t i : this->rx_buffer_)  // Add all bytes together
    checksum += i;

  if (checksum != 0)  // Check if checksum is valid
  {
    ESP_LOGD(TAG, "Dropping invalid packet (checksum)");

    this->rx_buffer_.clear();  // Reset buffer
    return false;
  }

  // Check the counter of packets the AC started, answers carry the counter of our packet
  if (this->state_ == ACState::Ready && !is_answer(this->rx_buffer_) &&
      this->rx_buffer_[1] != this->receive_packet_count_) {
    // Normal after a packet we did not answer, answers carry the counter of the packet they answer anyway
    ESP_LOGD(TAG, "Correcting shifted rx counter");
    this->receive_packet_count_ = this->rx_buffer_[1];
  }

  return true;
}

/*
 * Field handling
 */

static climate::ClimateMode determine_mode(uint8_t mode) {
  switch (mode)  // Check mode
  {
    case 0x41:  // Auto
      return climate::CLIMATE_MODE_HEAT_COOL;
    case 0x42:  // Cool
      return climate::CLIMATE_MODE_COOL;
    case 0x43:  // Heat
      return climate::CLIMATE_MODE_HEAT;
    case 0x44:  // Dry
      return climate::CLIMATE_MODE_DRY;
    case 0x45:  // Fan only?
      return climate::CLIMATE_MODE_FAN_ONLY;
    default:
      ESP_LOGW(TAG, "Received unknown climate mode");
      return climate::CLIMATE_MODE_OFF;
  }
}

static const char *determine_fan_speed(uint8_t speed) {
  switch (speed) {
    case 0x32:  // 1
      return "1";
    case 0x33:  // 2
      return "2";
    case 0x34:  // 3
      return "3";
    case 0x35:  // 4
      return "4";
    case 0x36:  // 5
      return "5";
    case 0x41:  // Auto
      return "Automatic";
    default:
      ESP_LOGW(TAG, "Received unknown fan speed");
      return "Unknown";
  }
}

static const char *determine_preset(uint8_t preset) {
  switch (preset) {
    case 0x43:  // Quiet
      return "Quiet";
    case 0x42:  // Powerful
      return "Powerful";
    case 0x41:  // Normal
      return "Normal";
    default:
      ESP_LOGW(TAG, "Received unknown preset");
      return "Normal";
  }
}

static const char *determine_swing_vertical(uint8_t swing) {
  switch (swing) {
    case 0x42:  // Down
      return "down";
    case 0x45:  // Down center
      return "down_center";
    case 0x43:  // Center
      return "center";
    case 0x44:  // Up Center
      return "up_center";
    case 0x41:  // Up
      return "up";
    default:
      ESP_LOGW(TAG, "Received unknown vertical swing position");
      return "Unknown";
  }
}

static const char *determine_swing_horizontal(uint8_t swing) {
  switch (swing) {
    case 0x42:  // Left
      return "left";
    case 0x5C:  // Left center
      return "left_center";
    case 0x43:  // Center
      return "center";
    case 0x56:  // Right center
      return "right_center";
    case 0x41:  // Right
      return "right";
    default:
      ESP_LOGW(TAG, "Received unknown horizontal swing position");
      return "Unknown";
  }
}

static climate::ClimateSwingMode determine_swing(uint8_t swing) {
  switch (swing) {
    case 0x41:  // Both
      return climate::CLIMATE_SWING_BOTH;
    case 0x42:  // Off
      return climate::CLIMATE_SWING_OFF;
    case 0x43:  // Vertical
      return climate::CLIMATE_SWING_VERTICAL;
    case 0x44:  // Horizontal
      return climate::CLIMATE_SWING_HORIZONTAL;
    default:
      ESP_LOGW(TAG, "Received unknown swing mode");
      return climate::CLIMATE_SWING_OFF;
  }
}

static constexpr bool determine_nanoex(uint8_t nanoex) {
  switch (nanoex) {
    case 0x42:
      return false;
    default:
      return true;
  }
}

/*
 * Packet checks
 */

// Packet type 0x10 <type>. Some units set the highest bit in their answers, 0x90 <type> (reported for CS-RU*YKA).
static bool is_type(const std::vector<uint8_t> &packet, uint8_t type) {
  return (packet[2] & 0x7F) == 0x10 && packet[3] == type;
}

// The fields read from a query response as {offset of the key, key}, the value follows 2 bytes after the key. The AC
// answers with the keys in the order of CMD_POLL, 4 bytes each, which is what makes the offsets fixed.
static const uint8_t QUERY_RESPONSE_FIELDS[][2]{{12, 0x80}, {16, 0xB0}, {20, 0x31}, {24, 0xA0},
                                                {28, 0xA1}, {32, 0xA5}, {36, 0xA4}, {40, 0xB2},
                                                {48, 0x33}, {60, 0xBB}, {64, 0xBE}};

static bool is_usable_query_response(const std::vector<uint8_t> &packet) {
  if (packet.size() == QUERY_RESPONSE_LENGTH)
    return true;

  // Some units answer with a longer response (140 bytes reported for CS-RU*YKA), the last field (0x86) has a longer
  // value. Use it if every field we read is where we read it from.
  if (packet.size() < QUERY_RESPONSE_MIN_LENGTH) {
    ESP_LOGW(TAG, "Received invalid query response (%u bytes)", (unsigned) packet.size());
    return false;
  }

  for (const auto &field : QUERY_RESPONSE_FIELDS) {
    if (packet[field[0]] != field[1]) {
      ESP_LOGW(TAG, "Ignoring query response, field 0x%02X is not at offset %u", field[1], field[0]);
      return false;
    }
  }

  return true;
}

/*
 * Packet handling
 */

void PanasonicACWLAN::handle_packet() {
  if ((this->rx_buffer_[2] == 0x01 || this->rx_buffer_[2] == 0x11) &&
      this->rx_buffer_[3] == 0x01)  // Ping, 0x11 0x01 reported for CS-RU*YKA
  {
    ESP_LOGD(TAG, "Answering ping");
    send_answer(CMD_PING, sizeof(CMD_PING));
  } else if (this->rx_buffer_[2] == 0x11 && this->rx_buffer_[3] == 0x03)  // Telemetry, sent unasked by some units
  {
    ESP_LOGV(TAG, "Ignoring telemetry packet");
  } else if (this->rx_buffer_[2] == 0x00 && (this->rx_buffer_[3] == 0x4A || this->rx_buffer_[3] == 0x4C)) {
    // Sent by a CS-Z35ZKEW after the handshake (4C) and after every command (4A), and once more when not answered.
    // The answer is not known, without one the unit carries on.
    ESP_LOGD(TAG, "Not answering %02X %02X", this->rx_buffer_[2], this->rx_buffer_[3]);
  } else if (is_type(this->rx_buffer_, 0x89) || is_type(this->rx_buffer_, 0xC9))  // Received query response
  {
    ESP_LOGD(TAG, "Received query response (%02X %02X, %u bytes)", this->rx_buffer_[2], this->rx_buffer_[3],
             (unsigned) this->rx_buffer_.size());

    if (!is_usable_query_response(this->rx_buffer_))
      return;

    if (this->rx_buffer_[14] == 0x31)          // Check if power state is off
      this->mode = climate::CLIMATE_MODE_OFF;  // Climate is off
    else {
      this->mode = determine_mode(this->rx_buffer_[18]);  // Check mode if power state is not off
    }

    update_target_temperature((int8_t) this->rx_buffer_[22]);
    update_current_temperature((int8_t) this->rx_buffer_[62]);
    if (this->rx_buffer_[66] == 0x7E) {
      ESP_LOGV(TAG, "Outside temperature not available");  // Sent by CS-Z35ZKEW while it is off
    } else {
      update_outside_temperature((int8_t) this->rx_buffer_[66]);  // Set current (outside) temperature
    }

    StringRef horizontalSwing(determine_swing_horizontal(this->rx_buffer_[34]));
    StringRef verticalSwing(determine_swing_vertical(this->rx_buffer_[38]));

    update_swing_horizontal(horizontalSwing);
    update_swing_vertical(verticalSwing);

    bool nanoex = determine_nanoex(this->rx_buffer_[50]);

    update_nanoex(nanoex);

    this->set_custom_fan_mode_(determine_fan_speed(this->rx_buffer_[26]));
    this->set_custom_preset_(determine_preset(this->rx_buffer_[42]));

    this->swing_mode = determine_swing(this->rx_buffer_[30]);

    this->action = determine_action();  // Determine the current action of the AC

    this->publish_state();
  } else if (is_type(this->rx_buffer_, 0x88))  // Command ack
  {
    // The byte after the length is 0x00 if the AC accepted the command. A CS-Z35ZKEW answers a key it does not know
    // with 0x03, and does not apply or report it.
    if (this->rx_buffer_.size() > 7 && this->rx_buffer_[6] != 0x00) {
      ESP_LOGW(TAG, "AC did not accept the command (status %02X)", this->rx_buffer_[6]);
      this->poll_now_ = true;  // We already show the requested state, get the real one
    } else {
      ESP_LOGV(TAG, "Received command ack");
    }
  } else if (is_type(this->rx_buffer_, 0x0A))  // Report
  {
    ESP_LOGV(TAG, "Received report");
    send_answer(CMD_REPORT_ACK, sizeof(CMD_REPORT_ACK));

    if (this->rx_buffer_.size() < 13) {
      ESP_LOGE(TAG, "Report is too short to handle");
      return;
    }

    // Each field is [0x00 or 0x02] [key] [length] [value], the first key follows the header, packet length and pair
    // counter. Most values are 1 byte long, some are longer (0x86 has 46 bytes on CS-Z35ZKEW).
    int currentIndex = 12;
    bool power_on = false;
    bool power_off = false;
    bool has_mode = false;
    for (int i = 0; i < this->rx_buffer_[10]; i++, currentIndex += 3 + this->rx_buffer_[currentIndex + 1]) {
      if (currentIndex + 2 >= (int) this->rx_buffer_.size()) {
        ESP_LOGW(TAG, "Report pair %d out of bounds", i);
        break;
      }

      switch (this->rx_buffer_[currentIndex]) {
        case 0x80:  // Power mode
          switch (this->rx_buffer_[currentIndex + 2]) {
            case 0x30:  // Power mode on
              ESP_LOGV(TAG, "Received power mode on");
              power_on = true;  // The mode is a field of its own
              break;
            case 0x31:  // Power mode off
              ESP_LOGV(TAG, "Received power mode off");
              power_off = true;
              break;
            default:
              ESP_LOGW(TAG, "Received unknown power mode");
              break;
          }
          break;
        case 0xB0:  // Mode
          this->mode = determine_mode(this->rx_buffer_[currentIndex + 2]);
          has_mode = true;
          break;
        case 0x31:  // Target temperature
          ESP_LOGV(TAG, "Received target temperature");
          update_target_temperature((int8_t) this->rx_buffer_[currentIndex + 2]);
          break;
        case 0xA0:  // Fan speed
          ESP_LOGV(TAG, "Received fan speed");
          this->set_custom_fan_mode_(determine_fan_speed(this->rx_buffer_[currentIndex + 2]));
          break;
        case 0xB2:  // Preset
          ESP_LOGV(TAG, "Received preset");
          this->set_custom_preset_(determine_preset(this->rx_buffer_[currentIndex + 2]));
          break;
        case 0xA1:
          ESP_LOGV(TAG, "Received swing mode");
          this->swing_mode = determine_swing(this->rx_buffer_[currentIndex + 2]);
          break;
        case 0xA5:  // Horizontal swing position
          ESP_LOGV(TAG, "Received horizontal swing position");

          update_swing_horizontal(StringRef(determine_swing_horizontal(this->rx_buffer_[currentIndex + 2])));
          break;
        case 0xA4:  // Vertical swing position
          ESP_LOGV(TAG, "Received vertical swing position");

          update_swing_vertical(StringRef(determine_swing_vertical(this->rx_buffer_[currentIndex + 2])));
          break;
        case 0x33:  // nanoex mode
          ESP_LOGV(TAG, "Received nanoex state");

          update_nanoex(determine_nanoex(this->rx_buffer_[currentIndex + 2]));
          break;
        case 0x20:  // Seems related to nanoeX
        case 0x21:  // The others are asked for in CMD_POLL but not decoded yet
        case 0x32:
        case 0x34:
        case 0x35:
        case 0xBB:
        case 0xBE:
        case 0x86:  // Long value, sent after the handshake
        case 0x88:
          ESP_LOGV(TAG, "Ignoring report field 0x%02X: 0x%02X", this->rx_buffer_[currentIndex],
                   this->rx_buffer_[currentIndex + 2]);
          break;
        default:
          ESP_LOGW(TAG, "Report has unknown field 0x%02X: 0x%02X", this->rx_buffer_[currentIndex],
                   this->rx_buffer_[currentIndex + 2]);
          break;
      }
    }

    if (power_off) {
      this->mode = climate::CLIMATE_MODE_OFF;  // Wins over a mode in the same report, in any order
    } else if (power_on && !has_mode && this->mode == climate::CLIMATE_MODE_OFF) {
      this->poll_now_ = true;  // Turned on, but the report does not say in which mode
    }

    climate::ClimateAction action = determine_action();  // Determine the current action of the AC
    this->action = action;

    this->publish_state();
  } else if (this->rx_buffer_[2] == 0x01 && this->rx_buffer_[3] == 0x80)  // Answer for handshake 16
  {
    ESP_LOGI(TAG, "Panasonic AC component v%s initialized", VERSION);
    this->state_ = ACState::Ready;
    this->update_connection(true);
    this->status_clear_warning();
  } else {
    ESP_LOGW(TAG, "Received unknown packet");
  }
}

void PanasonicACWLAN::handle_handshake_packet() {
  if (this->rx_buffer_[2] == 0x01 && this->rx_buffer_[3] == 0x01)  // Some units ping during the handshake
  {
    ESP_LOGD(TAG, "Answering ping during handshake");
    send_answer(CMD_PING, sizeof(CMD_PING));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x89)  // Answer for handshake 2
  {
    ESP_LOGD(TAG, "Answering handshake [2/16]");
    send_command(CMD_HANDSHAKE_3, sizeof(CMD_HANDSHAKE_3));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x8C)  // Answer for handshake 3
  {
    ESP_LOGD(TAG, "Answering handshake [3/16]");
    send_command(CMD_HANDSHAKE_4, sizeof(CMD_HANDSHAKE_4));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x90)  // Answer for handshake 4
  {
    ESP_LOGD(TAG, "Answering handshake [4/16]");
    send_command(CMD_HANDSHAKE_5, sizeof(CMD_HANDSHAKE_5));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x91)  // Answer for handshake 5
  {
    ESP_LOGD(TAG, "Answering handshake [5/16]");
    send_command(CMD_HANDSHAKE_6, sizeof(CMD_HANDSHAKE_6));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x92)  // Answer for handshake 6
  {
    ESP_LOGD(TAG, "Answering handshake [6/16]");
    send_command(CMD_HANDSHAKE_7, sizeof(CMD_HANDSHAKE_7));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0xC1)  // Answer for handshake 7
  {
    ESP_LOGD(TAG, "Answering handshake [7/16]");
    send_command(CMD_HANDSHAKE_8, sizeof(CMD_HANDSHAKE_8));
  } else if (this->rx_buffer_[2] == 0x01 && this->rx_buffer_[3] == 0xCC)  // Answer for handshake 8
  {
    ESP_LOGD(TAG, "Answering handshake [8/16]");
    send_command(CMD_HANDSHAKE_9, sizeof(CMD_HANDSHAKE_9));
  } else if (this->rx_buffer_[2] == 0x10 && this->rx_buffer_[3] == 0x80)  // Answer for handshake 9
  {
    ESP_LOGD(TAG, "Answering handshake [9/16]");
    send_command(CMD_HANDSHAKE_10, sizeof(CMD_HANDSHAKE_10));
  } else if (this->rx_buffer_[2] == 0x10 && this->rx_buffer_[3] == 0x81)  // Answer for handshake 10
  {
    ESP_LOGD(TAG, "Answering handshake [10/16]");
    send_command(CMD_HANDSHAKE_11, sizeof(CMD_HANDSHAKE_11));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x98)  // Answer for handshake 11
  {
    ESP_LOGD(TAG, "Answering handshake [11/16]");
    send_command(CMD_HANDSHAKE_12, sizeof(CMD_HANDSHAKE_12));
  } else if (this->rx_buffer_[2] == 0x01 && this->rx_buffer_[3] == 0x80)  // Answer for handshake 12
  {
    ESP_LOGD(TAG, "Answering handshake [12/16]");
    send_command(CMD_HANDSHAKE_13, sizeof(CMD_HANDSHAKE_13));
  } else if (this->rx_buffer_[2] == 0x10 && this->rx_buffer_[3] == 0x88)  // Answer for handshake 13
  {
    // Ignore
    ESP_LOGD(TAG, "Ignoring handshake [13/16]");
  } else if (this->rx_buffer_[2] == 0x01 &&
             this->rx_buffer_[3] == 0x09)  // First unsolicited packet from AC containing rx counter
  {
    ESP_LOGD(TAG, "Received rx counter [14/16]");
    send_answer(CMD_HANDSHAKE_14, sizeof(CMD_HANDSHAKE_14));
  } else if (this->rx_buffer_[2] == 0x00 && this->rx_buffer_[3] == 0x20)  // Second unsolicited packet from AC
  {
    ESP_LOGD(TAG, "Answering handshake [15/16]");
    this->state_ = ACState::FirstPoll;  // Start delayed first poll
    send_answer(CMD_HANDSHAKE_15, sizeof(CMD_HANDSHAKE_15));
  } else {
    ESP_LOGW(TAG, "Received unknown packet during initialization");
  }
}

/*
 * Packet sending
 */

void PanasonicACWLAN::handle_set_queue_() {
  if (this->state_ == ACState::Ready)
    send_set_command();
}

// Sends the queued changes, or leaves them in the queue until the AC answered the previous packet
void PanasonicACWLAN::send_set_command() {
  if (this->set_queue_index_ == 0 || this->waiting_for_response_)
    return;

  // Size of packet is 3 * 4 (for the header, packet size, and key value pair counter)
  // setQueueIndex * 4 for the individual key value pairs
  int packetLength = (3 * 4) + (this->set_queue_index_ * 4);
  std::vector<uint8_t> packet(packetLength);

  // Mark this packet as a set command
  packet[2] = 0x10;
  packet[3] = 0x08;

  packet[4] = 0x00;                                  // Packet size header
  packet[5] = (4 * this->set_queue_index_) - 1 + 6;  // Packet size, key value pairs * 4, subtract checksum (-1), add 4
                                                     // for key value pair counter and 2 for rest of packet size
  packet[6] = 0x01;
  packet[7] = 0x01;

  packet[8] = 0x30;  // Key value pair counter header
  packet[9] = 0x01;
  packet[10] = this->set_queue_index_;  // Key value pair counter

  for (int i = 0; i < this->set_queue_index_; i++) {
    // The byte before each key: keys are 16 bit, 0x02 xx below 0x80 (target temperature, nanoeX, presets) and
    // 0x00 xx above, as in CMD_POLL, in the original adapter's poll and in the key list a CS-Z35ZKEW sends in its
    // answer to handshake 10. A CS-Z35ZKEW rejects 0x00 0x33. For the first key this is packet[11], for the others
    // the last byte of the pair before.
    packet[11 + (i * 4)] = this->set_queue_[i][0] < 0x80 ? 0x02 : 0x00;
    packet[12 + (i * 4) + 0] = this->set_queue_[i][0];  // Key
    packet[12 + (i * 4) + 1] = 0x01;                    // Unknown, always 0x01
    packet[12 + (i * 4) + 2] = this->set_queue_[i][1];  // Value
  }
  // The last byte, after the last value, is the checksum

  send_packet(packet, CommandType::Normal);
  this->set_queue_index_ = 0;
}

void PanasonicACWLAN::send_command(const uint8_t *command, size_t commandLength, CommandType type) {
  std::vector<uint8_t> packet(commandLength + 3);  // Reserve space for upcoming packet

  for (int i = 0; i < commandLength; i++)  // Loop through command
  {
    packet[i + 2] = command[i];  // Add to packet
  }

  send_packet(packet, type);  // Actually send the constructed packet
}

// Answers the packet the AC started that is being handled. The answer carries its counter, as with the original
// adapter, so a packet the AC sent but we did not answer does not shift the counter of the following answers.
void PanasonicACWLAN::send_answer(const uint8_t *command, size_t commandLength) {
  this->receive_packet_count_ = this->rx_buffer_[1];
  send_command(command, commandLength, CommandType::Response);
}

void PanasonicACWLAN::send_packet(std::vector<uint8_t> packet, CommandType type) {
  uint8_t length = packet.size();

  uint8_t checksum = 0;  // Checksum is calculated by adding all bytes together
  packet[0] = HEADER;    // Write header to packet

  uint8_t packetCount = this->transmit_packet_count_;  // Set packet counter

  if (type == CommandType::Response)
    packetCount = this->receive_packet_count_;  // Set the packet counter to the rx counter

  packet[1] = packetCount;  // Write to packet

  for (uint8_t i : packet)  // Loop through payload to calculate checksum
  {
    checksum += i;  // Add byte to checksum
  }

  checksum = (~checksum + 1);     // Compute checksum
  packet[length - 1] = checksum;  // Add checksum to end of packet

  this->last_packet_sent_ = millis();  // Save the time when we sent the last packet

  if (type == CommandType::Normal)  // Do not increase tx counter if this was a response
  {
    if (this->transmit_packet_count_ == 0xFE)
      this->transmit_packet_count_ = 0x01;  // Special case, roll over transmit counter after 0xFE
    else
      this->transmit_packet_count_++;  // Increase tx packet counter if this wasn't a response
  } else if (type == CommandType::Response) {
    if (this->receive_packet_count_ == 0xFE)
      this->receive_packet_count_ = 0x01;  // Special case, roll over receive counter after 0xFE
    else
      this->receive_packet_count_++;  // Increase rx counter if this was a response
  }

  if (type != CommandType::Response) {   // Don't wait for a response for responses
    this->waiting_for_response_ = true;  // Mark that we are waiting for a response
    if (!this->last_request_.empty()) {
      this->previous_was_resent_ = this->resends_ > 0;
      this->previous_counter_ = this->last_request_[1];
    }
    this->last_request_ = packet;  // Keep it, it is resent if the AC does not answer
    this->resends_ = 0;
  }

  write_array(packet);       // Write to UART
  log_packet(packet, true);  // Write to log
}

/*
 * Helpers
 */
void PanasonicACWLAN::handle_resend() {
  // Check if AC failed to respond in time, if nothing was received yet
  if (!this->waiting_for_response_ || millis() - this->last_packet_sent_ <= RESPONSE_TIMEOUT ||
      !this->rx_buffer_.empty())
    return;

  // During the handshake INIT_FAIL_TIMEOUT ends the resends
  const bool is_poll = this->last_request_[2] == CMD_POLL[0] && this->last_request_[3] == CMD_POLL[1];
  if (this->state_ == ACState::Ready && this->resends_ >= (is_poll ? MAX_POLL_RESENDS : MAX_RESENDS)) {
    this->waiting_for_response_ = false;

    if (is_poll) {
      ESP_LOGW(TAG, "AC does not answer anymore, starting the handshake over");
      this->status_set_warning();
      restart_handshake_();
      this->init_time_ -= INIT_TIMEOUT;  // Start now, not after a pause
    } else {
      ESP_LOGW(TAG, "AC did not answer the command after %u resends, giving up", this->resends_);
      this->poll_now_ = true;  // Get the real state, or find out that the connection is gone
    }
    return;
  }

  ESP_LOGD(TAG, "Resending previous packet");
  this->resends_++;
  this->last_packet_sent_ = millis();
  write_array(this->last_request_);  // Same counter, it is the same packet
  log_packet(this->last_request_, true);
}

void PanasonicACWLAN::set_value(uint8_t key, uint8_t value) {
  // A newer value replaces one that is still waiting to be sent
  for (uint8_t i = 0; i < this->set_queue_index_; i++) {
    if (this->set_queue_[i][0] == key) {
      this->set_queue_[i][1] = value;
      return;
    }
  }

  if (this->set_queue_index_ >= 15) {
    ESP_LOGE(TAG, "Set queue overflow");
    this->set_queue_index_ = 0;
    return;
  }

  this->set_queue_[this->set_queue_index_][0] = key;
  this->set_queue_[this->set_queue_index_][1] = value;
  this->set_queue_index_++;
}

/*
 * Sensor handling
 */

void PanasonicACWLAN::on_vertical_swing_change(const StringRef& swing) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  ESP_LOGD(TAG, "Setting vertical swing position");

  // Remember the request: the AC reports it only after a while, reverting it before that must not be ignored
  this->vertical_swing_state_ = this->vertical_swing_select_->active_index().value_or(~0UL);

  if (swing == "down")
    set_value(0xA4, 0x42);
  else if (swing == "down_center")
    set_value(0xA4, 0x45);
  else if (swing == "center")
    set_value(0xA4, 0x43);
  else if (swing == "up_center")
    set_value(0xA4, 0x44);
  else if (swing == "up")
    set_value(0xA4, 0x41);

  send_set_command();
}

void PanasonicACWLAN::on_horizontal_swing_change(const StringRef &swing) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  ESP_LOGD(TAG, "Setting horizontal swing position");

  // Remember the request: the AC reports it only after a while, reverting it before that must not be ignored
  this->horizontal_swing_state_ = this->horizontal_swing_select_->active_index().value_or(~0UL);

  if (swing == "left")
    set_value(0xA5, 0x42);
  else if (swing == "left_center")
    set_value(0xA5, 0x5C);
  else if (swing == "center")
    set_value(0xA5, 0x43);
  else if (swing == "right_center")
    set_value(0xA5, 0x56);
  else if (swing == "right")
    set_value(0xA5, 0x41);

  send_set_command();
}

void PanasonicACWLAN::on_nanoex_change(bool state) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  this->nanoex_state_ = state;  // Remember the request, so reverting it before the AC reports it is not ignored

  if (state) {
    ESP_LOGV(TAG, "Turning nanoex on");
    set_value(0x33, 0x45);  // nanoeX on
  } else {
    ESP_LOGV(TAG, "Turning nanoex off");
    set_value(0x33, 0x42);  // nanoeX off
  }

  send_set_command();
}

void PanasonicACWLAN::on_eco_change(bool state) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  return;

  // TODO: implement eco

  // if (state) {
  //   ESP_LOGV(TAG, "Turning eco on");
  //   set_value(..., ...);  // eco on
  // } else {
  //   ESP_LOGV(TAG, "Turning eco off");
  //   set_value(..., ...);  // eco off
  // }

  // send_set_command();
}

void PanasonicACWLAN::on_econavi_change(bool state) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  return;

  // TODO: implement econavi

  // if (state) {
  //   ESP_LOGV(TAG, "Turning econavi on");
  //   set_value(..., ...);  // econavi on
  // } else {
  //   ESP_LOGV(TAG, "Turning econavi off");
  //   set_value(..., ...);  // econavi off
  // }

  // send_set_command();
}

void PanasonicACWLAN::on_mild_dry_change(bool state) {
  if (this->state_ != ACState::Ready) {
    ESP_LOGW(TAG, "Not connected to the AC yet, ignoring the command");
    return;
  }

  return;

  // TODO: implement mild_dry

  // if (state) {
  //   ESP_LOGV(TAG, "Turning mild_dry on");
  //   set_value(..., ...);  // mild_dry on
  // } else {
  //   ESP_LOGV(TAG, "Turning mild_dry off");
  //   set_value(..., ...);  // mild_dry off
  // }

  // send_set_command();
}

}  // namespace WLAN
}  // namespace panasonic_ac
}  // namespace esphome
