#pragma once

#include "esphome/components/climate/climate.h"
#include "esphome/components/climate/climate_mode.h"
#include "esppac.h"

namespace esphome {
namespace panasonic_ac {
namespace WLAN {

static const uint8_t HEADER = 0x5A;      // The header of the protocol, every packet we send starts with this
static const uint8_t HEADER_ALT = 0x3A;  // Some units answer with this (reported for CS-RU*YKA)

static const size_t QUERY_RESPONSE_LENGTH = 125;     // Length of the query response the field offsets were taken from
static const size_t QUERY_RESPONSE_MIN_LENGTH = 68;  // Shortest query response that holds every field we read

static const int INIT_TIMEOUT = 10000;       // Time to wait before initializing after boot
static const int INIT_END_TIMEOUT = 10000;   // Time to wait for last handshake packet
static const int FIRST_POLL_TIMEOUT = 650;   // Time to wait before requesting the first poll
static const int POLL_INTERVAL = 30000;      // The interval at which to poll the AC
static const int RESPONSE_TIMEOUT = 600;     // The timeout after which we expect a response to our last command
static const uint8_t MAX_RESENDS = 3;        // Resend an unanswered command this often once the handshake is done
static const uint8_t MAX_POLL_RESENDS = 15;  // Same for a poll (about 10 s), after that the handshake is started over
static const int INIT_FAIL_TIMEOUT = 30000;  // The timeout after which the handshake is started over

enum class ACState {
  Initializing,     // Before first handshake packet is sent
  Handshake,        // During the initial handshake
  FirstPoll,        // After the handshake, before polling for the first time
  HandshakeEnding,  // After the first poll, waiting for the last handshake packet
  Ready             // All done, ready to receive regular packets
};

class PanasonicACWLAN : public PanasonicAC {
 public:
  void control(const climate::ClimateCall &call) override;

  void on_horizontal_swing_change(const StringRef &swing) override;
  void on_vertical_swing_change(const StringRef &swing) override;
  void on_nanoex_change(bool nanoex) override;
  void on_eco_change(bool eco) override;
  void on_econavi_change(bool eco) override;
  void on_mild_dry_change(bool mild_dry) override;
  void on_heat_8_15_change(bool heat_8_15) override {}  // CNT only

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  ACState state_ = ACState::Initializing;  // Stores the internal state of the AC, used during initialization

  uint8_t transmit_packet_count_ = 0;  // Counter used in packet (2nd byte) when we are sending packets
  uint8_t receive_packet_count_ = 0;   // Counter used in packet (2nd byte) when AC is sending us packets

  std::vector<uint8_t> last_request_;  // Last packet we sent that the AC has to answer, resent as is
  uint8_t resends_ = 0;                // Resends of last_request_ so far
  bool previous_was_resent_ = false;   // Whether the packet before last_request_ was resent
  uint8_t previous_counter_ = 0;       // Its counter
  bool poll_now_ = false;              // Poll as soon as possible, the state we show may be wrong

  uint8_t set_queue_[16][2];     // Queue to store the key/value for the set commands
  uint8_t set_queue_index_ = 0;  // Stores the index of the next key/value set

  void restart_handshake_();
  void handle_init_packets();
  void handle_received_packet();
  bool is_repeated_answer_();
  void handle_handshake_packet();

  void handle_poll();
  bool verify_packet();
  void handle_packet();

  void send_set_command();
  void handle_set_queue_();
  void send_command(const uint8_t *command, size_t commandLength, CommandType type = CommandType::Normal);
  void send_answer(const uint8_t *command, size_t commandLength);
  void send_packet(std::vector<uint8_t> packet, CommandType type = CommandType::Normal);

  void handle_resend();

  void set_value(uint8_t key, uint8_t value);
};

}  // namespace WLAN
}  // namespace panasonic_ac
}  // namespace esphome
