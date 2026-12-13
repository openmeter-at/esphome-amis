// SPDX-License-Identifier: MIT
// ESPHome component for the Siemens AMIS smart meter (TD-3511/TD-3512, Netz Oberoesterreich), based on libamis.
#pragma once

#include <string>
#include <vector>

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/uart/uart.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

#include "esphome/core/preferences.h"

#include "demand.h"

#include <amis.h>  // libamis; its namespace is ::amis, this component's is esphome::amis_meter

// Oldest libamis this component builds with (LIBAMIS_VERSION_NUM is new in 0.6.0, so 0.5.0 and older lack it).
// Keep in step with LIBAMIS_DEFAULT_SOURCE in __init__.py.
#define AMIS_METER_LIBAMIS_MIN_NUM 600
#if !defined(LIBAMIS_VERSION_NUM) || LIBAMIS_VERSION_NUM < AMIS_METER_LIBAMIS_MIN_NUM
#error "esphome-amis needs libamis 0.6.0 or newer: remove libamis_source from the amis config or point it to a newer libamis"
#endif

namespace esphome {
namespace amis_meter {

// The four energy counters, as index for the since_boot sensors and the exact text sensors
enum Counter : uint8_t {
  COUNTER_ENERGY_IMPORT = 0,           // 1.8.0
  COUNTER_ENERGY_EXPORT = 1,           // 2.8.0
  COUNTER_REACTIVE_ENERGY_IMPORT = 2,  // 3.8.1
  COUNTER_REACTIVE_ENERGY_EXPORT = 3,  // 4.8.1
  COUNTER_COUNT = 4,
};

// Quarter-hour demand: direction and which value
enum DemandDirection : uint8_t { DEMAND_IMPORT = 0, DEMAND_EXPORT = 1, DEMAND_DIRECTIONS = 2 };
enum DemandValue : uint8_t {
  DEMAND_MAX_CURRENT_MONTH = 0,
  DEMAND_MAX_PREVIOUS_MONTH = 1,
  DEMAND_RUNNING = 2,  // running quarter hour (sensor only)
  DEMAND_VALUES = 3,
};

class AmisComponent : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_key(const std::string &hex) { this->key_hex_ = hex; }
  void set_online_timeout(uint32_t ms) { this->online_timeout_ms_ = ms; }
  void set_replay_check(bool on) { this->reader_.set_replay_check(on); }
  void set_preference_hash(uint32_t hash) { this->preference_hash_ = hash; }
  // "amis", or "amis.<id>" with more than one instance, so the log tells the meters apart
  void set_log_tag(const char *tag) { this->tag_ = tag; }
  // Run the main loop without its pause between iterations (about 16 ms), so the E5 goes out sooner. Costs CPU
  // time and power; does not help against components that block the loop.
  void set_high_frequency_loop(bool on) { this->high_frequency_loop_ = on; }

  void set_iec_max_baud_char(char z) { this->iec_.set_max_baud_char(z); }
  void set_iec_repeat_fast_ack(bool on) { this->iec_.set_repeat_fast_ack(on); }
  void set_iec_total_timeout(uint32_t ms) { this->iec_.set_total_timeout_ms(ms); }
  // Try the next lower rate (19200 -> 9600 -> 300 Bd) if nothing readable arrives at the fast one (libamis >= 0.6)
  void set_iec_baud_fallback(bool on) { this->iec_.set_baud_fallback(on); }
  // Data rate of the last IEC readout (after on_iec_finished), 0 if there was no acknowledgement
  uint32_t iec_data_baud() const { return ::amis::IecReader::baud_for_char(this->iec_.data_baud_char()); }
  // How often the last IEC readout fell back to a lower rate
  uint8_t iec_fallbacks() const { return this->iec_.fallbacks(); }

#ifdef USE_SENSOR
  void set_import_active_energy_sensor(sensor::Sensor *s) { this->import_active_energy_ = s; }
  void set_export_active_energy_sensor(sensor::Sensor *s) { this->export_active_energy_ = s; }
  void set_import_reactive_energy_sensor(sensor::Sensor *s) { this->import_reactive_energy_ = s; }
  void set_export_reactive_energy_sensor(sensor::Sensor *s) { this->export_reactive_energy_ = s; }
  void set_import_active_power_sensor(sensor::Sensor *s) { this->import_active_power_ = s; }
  void set_export_active_power_sensor(sensor::Sensor *s) { this->export_active_power_ = s; }
  void set_import_reactive_power_sensor(sensor::Sensor *s) { this->import_reactive_power_ = s; }
  void set_export_reactive_power_sensor(sensor::Sensor *s) { this->export_reactive_power_ = s; }
  void set_active_power_sensor(sensor::Sensor *s) { this->active_power_ = s; }
  void set_inkasso_sensor(sensor::Sensor *s) { this->inkasso_ = s; }
  // Wh/varh since the first reading after boot: small numbers, so exact as float (see README)
  void set_since_boot_sensor(Counter c, sensor::Sensor *s) { this->since_boot_[c] = s; }
  void set_demand_sensor(DemandDirection d, DemandValue v, sensor::Sensor *s) {
    this->demand_sensor_[d][v] = s;
    this->demand_enabled_[d] = true;
  }
  // Value from the IEC billing data set. history 0 = current value ("1.6.0(...)"), n >= 1 = the n-th historic value
  // after it ("1.6.0*73(...)", newest first, so 1 = previous billing period)
  void add_billing_sensor(const std::string &obis, uint8_t history, sensor::Sensor *s) {
    this->billing_sensors_.push_back(BillingSensor{obis, history, s, NAN, 0});
  }
#endif
#ifdef USE_TEXT_SENSOR
  void set_meter_time_text_sensor(text_sensor::TextSensor *s) { this->meter_time_ = s; }
  void set_status_text_sensor(text_sensor::TextSensor *s) { this->status_ = s; }
  void set_serial_number_text_sensor(text_sensor::TextSensor *s) { this->serial_number_ = s; }
  void set_inventory_number_text_sensor(text_sensor::TextSensor *s) { this->inventory_number_ = s; }
  // The counter as exact decimal text in Wh/varh (a sensor is a 32-bit float), published only on change
  void set_exact_text_sensor(Counter c, text_sensor::TextSensor *s) { this->exact_[c] = s; }
  void set_demand_time_text_sensor(DemandDirection d, DemandValue v, text_sensor::TextSensor *s) {
    this->demand_time_[d][v] = s;
    this->demand_enabled_[d] = true;
  }
  // Time stamp (second bracket, e.g. "26-11-21 12:00") of a billing value as ISO 8601 with CET/CEST offset
  void add_billing_timestamp_text_sensor(const std::string &obis, uint8_t history, text_sensor::TextSensor *s) {
    this->billing_timestamps_.push_back(BillingTimestamp{obis, history, s, std::string(), 0});
  }
#endif
#ifdef USE_BINARY_SENSOR
  void set_online_binary_sensor(binary_sensor::BinarySensor *s) { this->online_ = s; }
#endif

  // IEC 62056-21 readout over the optical port (300 Bd 7E1). While it runs, and up to about a minute
  // afterwards, the meter sends no M-Bus data. Returns false if a readout is already running.
  bool read_identification() { return this->start_iec_(::amis::IecReader::Mode::kIdentOnly); }
  bool read_billing_data() { return this->start_iec_(::amis::IecReader::Mode::kReadout); }
  // Stops a running readout at once (nothing more is sent) and returns to M-Bus.
  void abort_iec();
  bool iec_active() const { return this->iec_.active(); }

  // The energy counters as exact integers, for lambdas (a sensor state is a 32-bit float, see README). They hold the
  // value of the last valid frame whether or not a sensor is configured for it, and keep it while the meter sends
  // nothing (check the online binary sensor for that). 0 until has_reading() is true.
  bool has_reading() const { return this->counter_valid_ != 0; }
  // 1.8.0
  uint32_t import_active_energy_wh() const { return this->counter_value_[COUNTER_ENERGY_IMPORT]; }
  // 2.8.0
  uint32_t export_active_energy_wh() const { return this->counter_value_[COUNTER_ENERGY_EXPORT]; }
  // 3.8.1
  uint32_t import_reactive_energy_varh() const { return this->counter_value_[COUNTER_REACTIVE_ENERGY_IMPORT]; }
  // 4.8.1
  uint32_t export_reactive_energy_varh() const { return this->counter_value_[COUNTER_REACTIVE_ENERGY_EXPORT]; }

  void add_on_iec_line_trigger(Trigger<std::string, std::string, std::string, std::string> *t) {
    this->iec_line_triggers_.push_back(t);
  }
  void add_on_iec_finished_trigger(Trigger<bool, std::string, std::string> *t) {
    this->iec_finished_triggers_.push_back(t);
  }

 protected:
  void handle_reading_();
  void handle_counter_(Counter c, bool present, uint32_t value);
  void handle_demand_(DemandDirection d, int64_t utc, uint32_t wh);
  void publish_demand_maxima_(DemandDirection d);
  void merge_billed_demand_();
  void set_status_(const std::string &status);
  void update_online_(uint32_t now);
  void handle_rejected_(uint32_t now);

  bool start_iec_(::amis::IecReader::Mode mode);
  void handle_iec_(uint8_t actions);
  void finish_iec_(bool success);
  void set_uart_(uint32_t baud, uint8_t data_bits);
  void discard_input_();

  ::amis::Reader reader_;
  ::amis::IecReader iec_;
  ::amis::IecReader::Mode iec_mode_{::amis::IecReader::Mode::kIdentOnly};
  uint8_t iec_fallbacks_seen_{0};
  std::string key_hex_;
  uint32_t online_timeout_ms_{5000};
  const char *tag_{"amis"};
  bool high_frequency_loop_{false};
  HighFrequencyLoopRequester high_frequency_;
  ::amis::Error rejected_error_{::amis::Error::kNone};
  uint32_t rejected_count_{0};  // rejected frames since the last warning (0 = none since the last good one)
  uint32_t rejected_log_ms_{0};
  uint32_t last_online_check_ms_{0};
  int8_t online_state_{-1};  // -1 = not published yet
  std::string last_status_;
  std::string last_error_;

  QuarterHourDemand demand_[DEMAND_DIRECTIONS];
  ESPPreferenceObject demand_pref_[DEMAND_DIRECTIONS];
  bool demand_enabled_[DEMAND_DIRECTIONS]{};
  // Maxima 1.6.0 / 2.6.0 (current and previous month) from the running readout, merged when it completes
  struct BilledDemand {
    float watts;   // NAN = not in the data set
    uint32_t ts;   // UTC seconds, 0 = no time stamp
    uint8_t seen;  // historic values of the code seen in the running readout
  };
  BilledDemand billed_demand_[DEMAND_DIRECTIONS][2]{};
  int64_t last_meter_utc_{0};  // meter time of the last frame, 0 = none yet
  uint32_t preference_hash_{0};

  uint32_t counter_value_[COUNTER_COUNT]{};  // last value from the meter
  uint8_t counter_valid_{0};                // bit per counter
  uint32_t counter_base_[COUNTER_COUNT]{};   // value at the first reading after boot
  uint8_t counter_have_base_{0};             // bit per counter
  uint32_t counter_last_[COUNTER_COUNT]{};   // last value published as exact text
  uint8_t counter_exact_sent_{0};            // bit per counter

  std::vector<Trigger<std::string, std::string, std::string, std::string> *> iec_line_triggers_;
  std::vector<Trigger<bool, std::string, std::string> *> iec_finished_triggers_;

#ifdef USE_SENSOR
  struct BillingSensor {
    std::string obis;
    uint8_t history;
    sensor::Sensor *sensor;
    float pending;  // value from the running readout, published only when it completes
    uint8_t seen;   // historic values of this code seen in the running readout
  };
  std::vector<BillingSensor> billing_sensors_;
  sensor::Sensor *import_active_energy_{nullptr};
  sensor::Sensor *export_active_energy_{nullptr};
  sensor::Sensor *import_reactive_energy_{nullptr};
  sensor::Sensor *export_reactive_energy_{nullptr};
  sensor::Sensor *import_active_power_{nullptr};
  sensor::Sensor *export_active_power_{nullptr};
  sensor::Sensor *import_reactive_power_{nullptr};
  sensor::Sensor *export_reactive_power_{nullptr};
  sensor::Sensor *active_power_{nullptr};
  sensor::Sensor *inkasso_{nullptr};
  sensor::Sensor *since_boot_[COUNTER_COUNT]{};
  sensor::Sensor *demand_sensor_[DEMAND_DIRECTIONS][DEMAND_VALUES]{};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *meter_time_{nullptr};
  text_sensor::TextSensor *status_{nullptr};
  text_sensor::TextSensor *serial_number_{nullptr};
  text_sensor::TextSensor *inventory_number_{nullptr};
  struct BillingTimestamp {
    std::string obis;
    uint8_t history;
    text_sensor::TextSensor *sensor;
    std::string pending;  // ISO 8601, published only when the readout completes
    uint8_t seen;
  };
  std::vector<BillingTimestamp> billing_timestamps_;
  text_sensor::TextSensor *demand_time_[DEMAND_DIRECTIONS][DEMAND_VALUES]{};
  text_sensor::TextSensor *exact_[COUNTER_COUNT]{};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *online_{nullptr};
#endif
};

template<typename... Ts> class ReadIdentificationAction : public Action<Ts...>, public Parented<AmisComponent> {
 public:
  void play(const Ts &...x) override { this->parent_->read_identification(); }
};

template<typename... Ts> class ReadBillingDataAction : public Action<Ts...>, public Parented<AmisComponent> {
 public:
  void play(const Ts &...x) override { this->parent_->read_billing_data(); }
};

template<typename... Ts> class AbortIecAction : public Action<Ts...>, public Parented<AmisComponent> {
 public:
  void play(const Ts &...x) override { this->parent_->abort_iec(); }
};

}  // namespace amis_meter
}  // namespace esphome
