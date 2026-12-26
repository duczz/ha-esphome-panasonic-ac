# Changelog

## [2.6.7] – 2026-12-26

**Please read before updating (breaking changes):**

- Only `type: wlan`: the options `auto` and `swing` are gone from the swing selects, they never did anything there. The positions of the remaining options move, so check automations that select by index. Nothing changes for `type: cnt`.
- The temperature and power sensors publish on every poll (CN-CNT: 5 s, CN-WLAN: 30 s), not only on a change. `on_value` automations in the ESPHome YAML run that often as well.
- `inverted` is no longer accepted for the switches of this component.
- The UART has to be set to `baud_rate: 9600` and `parity: EVEN` (data and stop bits stay at their defaults 8 and 1), anything else is rejected when compiling. Both protocols use these settings.
- The offset sliders keep their value over a reboot. Before, they went back to the value from the YAML.

### ✨ New Features

- **`connection_sensor`** — Optional binary sensor that shows whether the AC still answers. Before, the entities just kept their last state.
- **Offset Sliders Are Stored** — `current_temperature_offset_number` and `outside_temperature_offset_number` keep their value over a reboot. The static offset from the YAML is used until the slider is moved for the first time. On an ESP8266 this needs `esp8266: restore_from_flash: true` to also survive a power cut.
- **UART Settings Are Checked** — A wrong baud rate or parity is reported when compiling.
- **Configuration in the Log** — The version, offsets and configured entities are logged at startup and when a log client connects. This needs `logger: level: DEBUG`, the ESPHome default, with `INFO` it is left out. Please include this in issues.

### 🐛 Bug Fixes

- **CN-CNT: Wrong kWh Values From `total_daily_energy`** — `current_power_consumption` was only published when it changed. `total_daily_energy` counts the time since the last reading with the new value, so hours at a constant 32 W were missing or counted with the power of the next cycle. Measured on a real unit over 71 hours: 3.77 kWh instead of 2.58 kWh. Every poll is published now. **Affected:** everyone using the kWh recipe from the README. Values already recorded are not corrected.
- **Setpoint Outside 16–30 °C With an Offset** — The offset was applied without checking the result. With `+3`, a target of 16 °C was sent as 13 °C, which together with Heat and fan `5` starts 8/15 °C heating on units that have it, with `-5` a target of 30 °C was sent as 35 °C. The value sent to the AC is limited now, the shown target moves to what the AC really uses. 8/15 °C heating with `heat_8_15_switch` works as before. **Affected:** setups with `current_temperature_offset`.
- **Setpoint Rounded Down** — Setpoints that are not a multiple of 0.5 °C were cut off instead of rounded, e.g. 73 °F became 22.5 °C instead of 23 °C. **Affected:** mainly Home Assistant setups in °F.
- **CN-CNT: `inside_temperature` Without Values** — The sensor got no values while an external `current_temperature_sensor` was in use.
- **Temperature Filters Swallowed Updates** — A new reading was compared with the filtered value, so it was dropped if both happened to be equal. Every poll is published now, the filters decide.
- **Implausible Temperatures** — The offset could overflow, a placeholder of 126 °C with an offset of `+5` was shown as -125 °C. Values below -60 °C are now discarded as well.
- **CN-CNT: State After a Reboot** — The first poll is sent right after boot instead of 5 s later, so the climate entity shows `off` for a shorter time.
- **CN-CNT: Errors for Units Without a Swing Position** — `Invalid index` is no longer logged on every poll after a swing select was used on a unit that does not report a position.
- **CN-WLAN: Lost Commands** — A command the AC did not answer was never sent again. The previous packet was repeated instead, in some cases every 0.6 s and without polling until the AC sent something. The command itself is now resent up to 3 times, after that the real state is polled. Changes made while an answer is outstanding are sent together afterwards.
- **CN-WLAN: AC Lost the Connection** — When the AC restarted while the ESP kept running, the component polled forever without an answer. It now starts the handshake again when a poll is not answered for about 10 s. A sync packet triggers such a poll right away.
- **CN-WLAN: Action After Boot** — The climate action stayed `off` until the AC sent its first report, also while it was running.
- **CN-WLAN: Rejected Commands** — After a command the AC did not accept, the real state is polled at once instead of showing the requested one for up to 30 s.
- **CN-WLAN: Power in Reports** — A report with "off" and a mode was shown as on, depending on the order. A report with only "on" now triggers a poll, it does not contain the mode.

### 🔧 Changes

- **Only `type: wlan`: `auto` and `swing` Removed From the Swing Selects** — **Nothing changes for `type: cnt`, both options keep working there.** On CN-WLAN they never moved the louvers: the component has no value for them and sent an empty command, while the select showed `auto`. To let the louvers swing on CN-WLAN, use the swing mode of the climate entity (`vertical`, `horizontal`, `both`). Automations that select `auto` or `swing` on a CN-WLAN unit need to be changed.
- **`inverted` Is Not Accepted for the Switches** — It made a switch toggle endlessly.
- **Log Messages** — Commands before the connection to the AC is ready are logged as ignored. On CN-CNT a warning is logged, and the component shows a warning state, when the AC does not answer for 30 s.

### 📖 Documentation and Tests

- **Example Config** — `ac.yaml.example` uses an API encryption key and an OTA password now. The template selects for mode, fan and preset are gone, the climate entity already offers all of them.
- **CI** — The tests and builds for ESP32-C3 and ESP8266 run on GitHub for every change, and weekly against the newest ESPHome release.

The protocol changes were checked against a simulated AC (`tests/`), not yet on real hardware.

## [2.6.6] – 2026-12-16

8/15 °C frost protection heating for CN-CNT, and support for CN-WLAN units that answer the DNSK-P11 protocol differently (first confirmed: CS-Z35ZKEW). **CN-WLAN:** set commands now send the 16-bit form `02 xx` for keys below `0x80` (target temperature, nanoeX, presets). This matches the poll command and was verified on a CS-Z35ZKEW, but not yet on a unit that worked with the old form. If target temperature, nanoeX or presets stop working on your CN-WLAN unit, please open an issue with a `VERBOSE` log.

### ✨ New Features

- **`heat_8_15_switch` (CNT)** — Optional switch for 8/15 °C heating (frost protection). On the CN-CNT bus this is not a separate flag: the AC runs it as Heat + fan 5 + a setpoint of 8–15 °C, and with any other fan speed it silently keeps 16 °C. Turning the switch on sends Heat, fan 5 and 15 °C (a setpoint already below 16 °C is kept, 15.5 °C becomes 15 °C), turning it off sends 16 °C and fan Automatic. With the switch configured the thermostat minimum is 8 °C: a setpoint below 16 °C in Heat enters 8/15, in other modes it is raised to 16 °C. With `current_temperature_offset` the setpoint shown in Home Assistant decides. Fan and preset changes are reverted while 8/15 is on, with a log line at `DEBUG`. The switch also follows 8/15 set with the IR remote. Without `heat_8_15_switch` nothing changes. Only enable it on units that have 8/15 °C heating (it depends on the model range, see your remote or manual). Verified on a Panasonic CS-NZ25YKE-1: the unit's 8/15 LED follows the switch in both directions.

- **CN-WLAN: Units That Answer Differently** — Some CN-WLAN units answer the DNSK-P11 protocol differently from the units this component was written against, so the handshake never finished or the AC state was never read. These answers are now understood, ported from [bl0ckstat/esphome-panasonic-ac](https://github.com/bl0ckstat/esphome-panasonic-ac) (tested there on CS-RU12YKA, CS-RU18YKA and CS-RU24YKA):
  - packets starting with `0x3A` instead of `0x5A`,
  - answers of type `0x90 …` instead of `0x10 …` (query response `90 C9`, command ack `90 88`, report `90 0A`),
  - query responses longer than 125 bytes. They are only used if every field sits at the offset it is read from, otherwise they are dropped with `Ignoring query response, field 0x.. is not at offset ..`,
  - pings of type `11 01`, and pings during the handshake,
  - telemetry packets (`11 03`), ignored at `VERBOSE` instead of logged as unknown.

  Every packet still has to pass the checksum. **Affected:** CN-WLAN units that send these answers, nothing changes for the others. Checked against a simulated AC (`tests/test_wlan_variants.py`), not yet on real hardware.

### 🐛 Bug Fixes

- **CN-WLAN: Handshake Answers Longer Than 256 Bytes** — Some units answer handshake 10 with a long list of their features, 297 bytes on one unit. The receive buffer was capped at 256 bytes, so the packet was cleared halfway (`Receive buffer overflow, clearing`) and handshake 10 was repeated until the component was marked as failed. The cap is now 1024 bytes, and packets are read by their length field: a busy loop no longer cuts a packet in two, and packets that arrive back to back are handled one after the other. Long packets are logged in lines of 64 bytes at `VERBOSE`, a single log line was cut off before. **Affected:** CN-WLAN units with a long feature list.
- **CN-WLAN: Sync Packets Made the Handshake Fail** — Every sync packet (`66 …`) moved the handshake deadline 10 s closer, so two of them during the handshake marked the component as failed within a second. A sync packet now only starts a handshake that is still waiting. **Affected:** CN-WLAN units that answer the handshake with sync packets, seen after the ESP restarted while the AC still held the old session.
- **CN-WLAN: Report Fields After a Long Value Were Misread** — The report parser took every value as 1 byte long. A field with a longer value (`0x86`, 46 bytes on a CS-Z35ZKEW) shifted all following fields, which were then read from the wrong bytes (`Report has unknown field 0x00: 0x01`), so a real change in the same report could be missed or a wrong one applied. Fields are now read by their length byte.
- **CN-WLAN: Answers Carry the Counter of the Packet They Answer** — As with the original adapter. Before, a packet the component does not answer (a CS-Z35ZKEW sends `00 4C` after the handshake) shifted the counter of the following answers, and the AC sent its next report again.
- **CN-WLAN: Outside Temperature `0x7E`** — Logged as not available at `VERBOSE` instead of an out of range warning on every poll. A CS-Z35ZKEW reports it while it is off.
- **CN-WLAN: Handshake Is Retried** — When the handshake does not finish within 30 s, it starts over after a 10 s pause instead of marking the component as failed until the next reboot. The component shows a warning until the handshake succeeds.
- **CN-WLAN: Keys Below `0x80` Are Sent as `02 xx`** — Keys are 16 bit: the byte before the key is `0x02` for keys below `0x80` (target temperature `02 31`, nanoeX `02 33`, presets `02 34`/`02 35`) and `0x00` for the others, as in the poll command, in the original adapter's poll and in the key list a CS-Z35ZKEW sends during the handshake. Set commands sent `0x00` for all of them. A CS-Z35ZKEW rejects `00 33`, so nanoeX could not be switched there. bl0ckstat/esphome-panasonic-ac sent `0x02` only when the target temperature was the first value of the command. **Affected:** all CN-WLAN setups, this is the one change in what is sent to the AC. Verified on a CS-Z35ZKEW for the target temperature and nanoeX.
- **CN-WLAN: Reverting a Switch or Select Before the AC Reported It** — nanoeX and the swing selects only sent a command if the new state differed from the one the AC last reported. Some units report a command only after about 1.4 s, so switching back within that time sent nothing, and the late report switched the entity back. The requested state is now remembered when the command is sent. The entity may still flip briefly when the late report arrives, it ends in the requested state. **Affected:** CN-WLAN.
- **CN-WLAN: Auto Comfort No Longer Offered** — The preset was offered on CN-WLAN as well, but only CN-CNT implements it, so choosing it only logged `Unsupported preset requested`. **Affected:** CN-WLAN.

### 🔧 Code Quality

- **CN-WLAN Log Messages** — Dropped packets log their header byte, query responses their type and length, unknown report fields their key and value. Report fields that are polled but not decoded yet (`0x21`, `0x32`, `0x34`, `0x35`, `0xBB`, `0xBE`) are logged at `VERBOSE` instead of as a warning.
- **CN-WLAN Resend Guard** — `handle_resend()` only resends if a command was sent before.
- **CN-WLAN: Rejected Commands Are Logged** — When the AC answers a command with a status other than `00` (a CS-Z35ZKEW answers `03` for a key it does not know and does not apply it), `AC did not accept the command (status ..)` is logged as a warning.
- **CN-CNT: Target Temperature Clamped Before Conversion** — The raw setpoint sent to the AC is limited to at least 0 before it is converted, with or without `heat_8_15_switch`. Only matters with a `current_temperature_offset` above 8, where a low setpoint used to give an undefined value.
- **CN-WLAN: Packets Without a Known Answer** — `00 4A` and `00 4C`, which a CS-Z35ZKEW sends after every command and after the handshake, are logged at `DEBUG` instead of as unknown packets. `Correcting shifted rx counter` is logged at `DEBUG` too: it is expected after such a packet, and answers carry the AC's counter now.

### 📖 Documentation

- **8/15 °C Heating** — New README section with the configuration, the two ways to use it in Home Assistant and a warning about the fan speed and automations.
- **Reported Working Models** — New table in the README with the models users confirmed: CS-E12QKEW, CS-Z35CKEW / CU-Z35CKE and CS-NZ25YKE-1 (CN-CNT), CS-Z35ZKEW / CU-Z35ZKE (CN-WLAN).
- **ESP32-C3 Wi-Fi Hint** — `README.CZTACG1.md` explains `wifi: output_power` for ESP32-C3 boards that do not connect when powered from CN-CNT.
- **Quick Links** — Links to installation, configuration, examples and changelog below the README intro.

## [2.6.5] – 2026-11-25

A release for CN-CNT setups (CZ-TACG1): command confirmation with automatic resend, plus several bug fixes. WLAN (DNSK-P11) is unaffected.

### ✨ New Features

- **Command Confirmation (CNT)** — Every command is now kept until the AC confirms the requested state (for at most 5 minutes), and resent if it still reports the old one. If the AC reports a third state, for example because the IR remote was used, the retry is dropped and the external change wins. Resends, confirmations after a resend and giving up are visible at the default log level. Verified on a Panasonic CS-Z50UFEAW (outdoor unit CU-Z50UBEA) over CN-CNT: fan, vertical swing, nanoeX and preset changes were confirmed by the AC. Mode, target temperature, Econavi, mild dry and Eco were not changed in that test. It is on by default, `command_retries: 0` turns it off.
- **`command_retries` and `command_confirm_delay` (CNT)** — Two optional settings for the new command verification. `command_retries` (0 to 10, default `5`) sets how often an unconfirmed command is resent, `0` turns the verification off: each command is sent once and not checked. `command_confirm_delay` (`250ms` to `5s`, default `1s`) sets how long after a command the AC is polled to verify it, instead of waiting up to 5 s for the next regular poll. That poll is repeated up to 5 times while the AC stays silent.

### 🐛 Bug Fixes

- **Change After a Missed Command Undid It (CNT)** — If the AC missed a command and the next poll reported the old state, a following change was built from that old state and dropped the first one. It now starts from the unconfirmed command. Reverting a swing select or a switch before the AC confirmed the change is no longer ignored either.
- **CN-CNT: Valid Poll Reply Dropped When Noise Bytes Precede It** — With TX→RX crosstalk in the wiring (e.g. a level shifter echoing our own poll back as distorted bytes), the echo and the real reply ended up in one read buffer. `verify_packet()` then rejected the whole buffer (`Dropping invalid packet (length mismatch)`), so the component never reached the ready state. The receive path now skips leading bytes up to the first complete packet (header, matching length byte, zero checksum). A buffer that already is a complete packet is left untouched, and the skipped byte count is logged at `VERBOSE`. **Affected:** CN-CNT setups with leading noise before the reply; clean setups behave as before. Fixing the wiring is still the better cure. Checked offline against constructed packets, not yet on real hardware.
- **CN-CNT: Echo of Our Own Packet Shown as "Off, 0 °C"** — On some wirings the line returns the request we just sent, byte for byte, while the indoor unit is busy. The echoed poll (`70 0A 00 … 86`) is a well-formed packet, so it was decoded as mode off / 0 °C and the climate entity flipped for one or two poll intervals. The component now remembers the last transmitted packet and ignores an identical received one (logged at `DEBUG`). **Affected:** CN-CNT setups that echo; others behave as before. Not yet tested on real hardware.
- **CN-CNT: Quick Follow-up Command Reverted the First One** — A second `control()` call arriving after the first command was sent but before the AC's reply was processed (~100–180 ms) was built from the stale state and silently undid the first, e.g. `set_hvac_mode: heat` followed by `set_temperature` (as sent by the HomeKit bridge) switched the unit on and straight off again. After sending, the sent command is now stored as the current state; the next poll still overwrites it with the real one, so a rejected command is corrected. Not yet tested on real hardware.

### 📖 Documentation

- **External Temperature Sensor From Home Assistant** — README and `ac.yaml.example` now show how to feed a Home Assistant sensor into `current_temperature_sensor` (via a `homeassistant` platform sensor with an `id`; `entity_id` is not accepted there).

## [2.6.4] – 2026-11-21

A small bug-fix release. **No functional changes** — AC control, protocol handling and all entities behave exactly as in 2.6.3.

### 🐛 Bug Fixes

- **Build Fails with `logger: level: VERBOSE` on ESPHome 2026.11 and Newer** ([#4](https://github.com/duczz/ha-esphome-panasonic-ac/issues/4)) — Compiling failed with `'format_hex_pretty' was not declared in this scope` when the log level was `VERBOSE` or higher, for example when a package raised it. **Affected:** ESPHome 2026.11 and newer, and only at `VERBOSE` or higher; at the default level and on older ESPHome versions the build was fine. The `std::string` overload of `format_hex_pretty` lives in `esphome/core/alloc_helpers.h`, which ESPHome 2026.11 no longer includes via `helpers.h`. `log_packet()` now uses the stack-based `format_hex_pretty_to()`, available since ESPHome 2026.4 (the minimum for this fork), so it works on all supported versions.

### 🔧 Changed Log Format

- With `VERBOSE` logging the raw packet lines look slightly different: `TX: AA:BB:CC` instead of `TX: AA.BB.CC (3)` (separator `:`, no length suffix).

## [2.6.3] – 2026-09-21

A small maintenance release. **No functional changes** — AC control, protocol handling and all entities behave exactly as in 2.6.2.

### 🔧 Code Quality

- **Clean Builds (No More Compiler Warnings)** — Building the component no longer prints six `-Wempty-body` warnings ("suggest braces around empty body in an 'else' statement") in `esppac_cnt.cpp` and `esppac_wlan.cpp`. `ESP_LOGV` compiles to an empty statement at log level `INFO`, so GCC flagged the unbraced `else` branches. Braces added; behaviour unchanged.

### 📖 Documentation

- **Daily Energy Recipe** — README and `ac.yaml.example` now show how to get a `Total Daily Energy` sensor in kWh from `current_power_consumption` (`total_daily_energy` platform, `multiply: 0.001`, `time: homeassistant`). The power sensor needs an `id:` for this.
- **Supported Values** — New README section "Entities and supported values" listing what the climate entity and its selects/switches accept.
- **Sensor Filtering** — Documented how to use an external temperature sensor and that implausible readings from the AC are discarded automatically.
- **`refresh: always` Hint Fixed in `ac.yaml.example`** — The commented-out `refresh: always` line was indented inside `source:`, where ESPHome does not accept it. It now sits on the same level as `source:` and `components:`, so uncommenting it works. The README cache section points to it as an alternative to "Clean Build Files".
- **README Feature List** — Now also lists the compressor-based climate action and the Auto Comfort preset.
- **README & CHANGELOG Layout** — Table of Contents moved to the top, fork section slimmed down and pointing to the CHANGELOG, CHANGELOG restyled to the emoji-section schema.

## [2.6.2] – 2026-07-04

### ✨ New Features

- **Compressor-Based Climate Action (CNT, opt-in)** — The climate action (`Cooling` / `Heating` / `Idle`) now reflects the AC's **real compressor state** instead of a temperature guess. Home Assistant shows `Idle` when the room is satisfied and the compressor is off, and `Cooling` / `Heating` only when it is really running. Reverse-engineered from the CN-CNT poll response (byte 12: the high nibble encodes the mode, bit `0x04` the compressor state) and verified on a **Panasonic CS-E12QKEW** by correlating the byte against power draw across cool/heat/idle. **Off by default** — enable with `compressor_action: true` on a `type: cnt` climate. Other AC models are unaffected and fall back automatically if their reading is implausible; defrost cycles report `Idle`. Works at any logger level — the byte is read from the packet, not the log.

### 🐛 Bug Fixes

- **`%d` Format Specifier with a `float`** — An incorrect `%d` format specifier used with a `float` in a verbose debug log (`set_current_temperature_offset`) caused undefined behaviour that could print garbage. Logging only; no effect on AC control.

### 🔧 Code Quality

- **`°C` Unit on Offset Sliders** — The live temperature offset number entities (`current_temperature_offset_number` / `outside_temperature_offset_number`) now default to `°C` as their unit of measurement.
- **Internal Cleanup** — Added `#pragma once` include guards to the CNT/WLAN and command headers, gave `determine_power_consumption` internal linkage (`static`), removed no-op `(int8_t)` casts, and made `PanasonicACNumber::control` `protected` for consistency with the select/switch wrappers.

## [2.6.1] – 2026-05-31

### ✨ New Features

- **External Temperature Sensor Fallback** — If an external `current_temperature_sensor` becomes unavailable (e.g. reports `NaN` from an empty battery or a lost connection), the integration now gracefully falls back to the AC's internal temperature sensor until the external sensor recovers. Works on both CNT and WLAN.
- **Live Temperature Offset Adjustments** ([#179](https://github.com/DomiStyle/esphome-panasonic-ac/issues/179)) — Adjust `current_temperature_offset` and `outside_temperature_offset` dynamically from Home Assistant without recompiling ESPHome. The new `current_temperature_offset_number` and `outside_temperature_offset_number` options expose sliders directly in HA.
- **Auto Comfort Preset (CNT)** — The Auto Comfort preset can now be selected straight from Home Assistant. Selecting it sends bit `0x20` in the preset byte; switching back to Normal/Powerful/Quiet clears it cleanly via the `0xD0` mask. Reverse-engineered from UART logs by comparing the AC's response to the IR remote's Auto Comfort button.
- **Expanded `ac.yaml.example`** — Now ships with substitutions, the `esp-idf` framework, template selects for Fan Mode / Mode / Preset Mode with `on_state` sync lambdas, and a `refresh: always` hint for cache issues.

### 🐛 Bug Fixes

- **CNT Climate Action Always "Off"** — `determine_action()` was never called in the CNT poll handler, so the action stayed at the default `CLIMATE_ACTION_OFF` regardless of mode and temperature. Home Assistant now correctly shows `Cooling`, `Heating`, `Idle`, etc.
- **Preset Reset Mask When Changing Fan Mode (CNT)** — The fan mode change handler used mask `0xF0` to reset the preset, which did not clear the Auto Comfort bit (`0x20`). Changed to `0xD0` to match the preset handler.
- **Deprecated `traits()` Registration Removed** — Custom fan modes and presets were registered in both `traits()` (deprecated) and `setup()` (new API) as a workaround. Testing confirmed the `setup()`-only path works correctly on ESPHome 2026.5.1, so the deprecated `traits()` calls were removed — no more deprecation warnings during build.

### ℹ️ Known Limitations

- **nanoe-G is not supported on CZ-TACG1 (CNT)** — The CN-CNT serial protocol does not expose nanoe-G; pressing the button on the IR remote produces no change in the UART data stream. The Comfort Cloud API includes nanoe-G (NanoeMode values `3`/ModeG and `4`/All), which suggests it may be reachable via the DNSK-P11 WLAN protocol, but this is unconfirmed and not implemented.

## [2.6.0] – 2026-05-24

### ⚠️ Breaking Changes

- **ESPHome 2026.4+ required** — `custom_fan_mode` and `custom_preset` are now private members on the Climate class, and their getters return `StringRef` instead of `optional<std::string>`. If you read them in YAML lambdas, migrate:
  - `.custom_fan_mode.has_value()` → `!id(...).get_custom_fan_mode().empty()`
  - `.custom_fan_mode.value()` → `.get_custom_fan_mode()` (returns `StringRef`, compares directly with `"..."`)
  - `.custom_preset.has_value()` → `!id(...).get_custom_preset().empty()`
  - `.custom_preset.value()` → `.get_custom_preset()` (returns `StringRef`, compares directly with `"..."`)
  - **Do NOT compare with `nullptr`** — a `StringRef` vs `nullptr` comparison crashes (Load access fault).
- **Clear the ESPHome build cache after migrating** — Click **Clean Build Files** in the ESPHome dashboard (three-dot menu on your device) before compiling. Otherwise ESPHome may use a cached old version of the component and custom fan modes / presets won't work correctly.

### ✨ New Features

- **Inside Temperature Sensor** ([#184](https://github.com/DomiStyle/esphome-panasonic-ac/issues/184)) — New optional `inside_temperature` sensor that exposes the AC's internal temperature reading as a standalone entity for automations, dashboards and history graphs.
- **Defrost Sensor** ([#173](https://github.com/DomiStyle/esphome-panasonic-ac/pull/173)) — New optional `defrost_sensor` (binary sensor) that reports when the AC unit is defrosting. Supported on both CNT and WLAN.

### 🐛 Bug Fixes

- **Deprecated ClimateTraits Setters** ([#183](https://github.com/DomiStyle/esphome-panasonic-ac/issues/183), [#187](https://github.com/DomiStyle/esphome-panasonic-ac/pull/187)) — Registered `set_supported_custom_fan_modes()` and `set_supported_custom_presets()` in `setup()` on the Climate entity (new API). The deprecated `traits()` registration was kept alongside it because `ClimateCall::set_fan_mode()` did not find `setup()`-only modes on ESPHome 2026.5.x (both later removed in 2.6.1).
- **Temperature Offset Now Works on WLAN** ([#178](https://github.com/DomiStyle/esphome-panasonic-ac/pull/178)) — `current_temperature_offset` used to be CNT-only; it is now part of the common schema and works on both CNT and WLAN.
- **Econavi Toggle Destroying Preset & NanoeX State (CNT)** — `on_econavi_change` overwrote the entire shared byte instead of toggling only the econavi bit; turning econavi on reset the preset to Normal and disabled nanoeX.
- **NanoeX Toggle Destroying Econavi State (CNT)** — `on_nanoex_change` cleared the upper nibble of the shared byte, disabling econavi whenever nanoeX was toggled.
- **`determine_action()` in HEAT_COOL Mode** — In auto mode the action never returned `IDLE` and showed `COOLING` even below the target. Reworked with a proper deadband: `COOLING` above target+tolerance, `HEATING` below target-tolerance, `IDLE` in between.
- **WLAN Report Parser Out-of-Bounds** — Added a bounds check in the key-value pair loop to prevent out-of-bounds reads from malformed packets.
- **CNT Poll Response Missing Bounds Check** — `set_data()` accessed `rx_buffer_` indices up to 30 without verifying the packet size; a malformed short packet could cause out-of-bounds reads.
- **Unbounded Receive Buffer Growth (OOM)** — `rx_buffer_` had no size limit after moving from a fixed array to `std::vector`; UART noise could grow it indefinitely and crash the ESP32. Added a 256-byte limit with overflow protection.
- **Uninitialized Members** — The swing states (`vertical_swing_state_` / `horizontal_swing_state_`, could skip the first swing update), the WLAN command pointer (`last_command_` / `last_command_length_`, crash risk if `handle_resend()` fired first) and the timer members (`last_read_` / `last_packet_received_` / `init_time_` / `last_packet_sent_`) now all start from sane defaults.
- **`log_packet` Unnecessary Vector Copy** — Changed the parameter from pass-by-value to `const &`, avoiding a heap allocation on every log call.

## [2.5.0] – 2026-01-12

### 🛠 HA Compatibility

- **`StringRef` for Select Options** — Updated for ESPHome 2026.1.0 compatibility.

## [2.4.0] – 2025-11-15

### 🛠 HA Compatibility

- **ESPHome 2025.11+ Compatibility** — Fixed the deprecation warnings on ESPHome 2025.11.1 and updated the code to compile cleanly on 2025.11+.

## [2.3.0] – 2025-07-20

### 🐛 Bug Fixes

- **Deprecated Schema Warnings** — Fixed deprecated schema warnings in `climate.py`.

## [2.2.0]

### ✨ New Features

- **Temperature Offsets** — Added `current_temperature_offset` and `outside_temperature_offset`, with the offset limits raised to ±15 °.

## [2.1.0]

### ✨ New Features

- **Buffered CNT Commands** — CNT commands are now buffered before sending to prevent race conditions.
- **Vertical Swing "swing" Mode** — Added the `swing` vertical swing mode.
