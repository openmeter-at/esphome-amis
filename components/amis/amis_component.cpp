// SPDX-License-Identifier: MIT
#include "amis_component.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace amis_meter {


// The customer interface (M-Bus) runs at 9600 Bd 8E1, the IEC 62056-21 readout at 300 Bd (or faster) 7E1.
static constexpr uint32_t MBUS_BAUD = 9600;
static constexpr uint32_t REJECTED_LOG_INTERVAL_MS = 60000;

void AmisComponent::setup() {
  if (!this->reader_.set_key_hex(this->key_hex_.c_str())) {
    // the key is validated in YAML, so this should not happen
    ESP_LOGE(this->tag_, "Invalid key");
    this->mark_failed();
    return;
  }
  // The AMIS sends all 10 values in every frame (Netz OOe table 2): only accept complete frames.
  this->reader_.set_required_fields(::amis::Reading::kAll);
  this->set_status_("waiting for meter");
  if (this->high_frequency_loop_)
    this->high_frequency_.start();

  // Quarter-hour demand maxima survive restarts (in flash; written only on a new maximum or a new month)
  for (uint8_t d = 0; d < DEMAND_DIRECTIONS; d++) {
    if (!this->demand_enabled_[d])
      continue;
    this->demand_pref_[d] = global_preferences->make_preference<DemandStore>(this->preference_hash_ + d, true);
    DemandStore store;
    if (this->demand_pref_[d].load(&store))
      this->demand_[d].set_store(store);
    this->publish_demand_maxima_(static_cast<DemandDirection>(d));
  }
}

void AmisComponent::dump_config() {
  const char *const TAG = this->tag_;  // for the LOG_SENSOR macros
  ESP_LOGCONFIG(this->tag_, "AMIS smart meter (libamis %s):", LIBAMIS_VERSION);
  ESP_LOGCONFIG(this->tag_, "  Key: set");
  ESP_LOGCONFIG(this->tag_, "  Online timeout: %" PRIu32 " ms", this->online_timeout_ms_);
  if (this->high_frequency_loop_)
    ESP_LOGCONFIG(this->tag_, "  High frequency loop: on");
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Import active energy (1.8.0)", this->import_active_energy_);
  LOG_SENSOR("  ", "Export active energy (2.8.0)", this->export_active_energy_);
  LOG_SENSOR("  ", "Import reactive energy (3.8.1)", this->import_reactive_energy_);
  LOG_SENSOR("  ", "Export reactive energy (4.8.1)", this->export_reactive_energy_);
  LOG_SENSOR("  ", "Import active power (1.7.0)", this->import_active_power_);
  LOG_SENSOR("  ", "Export active power (2.7.0)", this->export_active_power_);
  LOG_SENSOR("  ", "Import reactive power (3.7.0)", this->import_reactive_power_);
  LOG_SENSOR("  ", "Export reactive power (4.7.0)", this->export_reactive_power_);
  LOG_SENSOR("  ", "Active power (1.7.0 - 2.7.0)", this->active_power_);
  LOG_SENSOR("  ", "Inkasso (1.128.0)", this->inkasso_);
  for (auto &b : this->billing_sensors_) {
    ESP_LOGCONFIG(this->tag_, "  Billing value %s, history %u:", b.obis.c_str(), b.history);
    LOG_SENSOR("    ", "Sensor", b.sensor);
  }
#endif
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Meter time", this->meter_time_);
  LOG_TEXT_SENSOR("  ", "Status", this->status_);
  LOG_TEXT_SENSOR("  ", "Serial number", this->serial_number_);
  LOG_TEXT_SENSOR("  ", "Inventory number", this->inventory_number_);
  for (auto &b : this->billing_timestamps_) {
    ESP_LOGCONFIG(this->tag_, "  Billing time stamp %s, history %u:", b.obis.c_str(), b.history);
    LOG_TEXT_SENSOR("    ", "Sensor", b.sensor);
  }
#endif
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Online", this->online_);
#endif
}

void AmisComponent::loop() {
  const uint32_t now = millis();

  if (this->iec_.active()) {
    uint8_t byte;
    while (this->iec_.active() && this->available() && this->read_byte(&byte))
      this->handle_iec_(this->iec_.push(byte, millis()));
    if (this->iec_.active())
      this->handle_iec_(this->iec_.poll(millis()));
    // No M-Bus frames during the readout: online goes off after online_timeout like without a meter
    this->update_online_(now);
    return;
  }

  // Byte by byte, so that exactly one E5 goes out per frame and it goes out at once: the meter expects it within
  // about 85 ms after the end of its frame.
  uint8_t byte;
  while (this->available() && this->read_byte(&byte)) {
    const uint8_t st = this->reader_.push(byte, millis());
    if (st & ::amis::Reader::kSendAck)
      this->write_byte(::amis::Reader::kAck);
    if (st & ::amis::Reader::kReading)
      this->handle_reading_();
    if (st & ::amis::Reader::kError)
      this->handle_rejected_(millis());
  }

  this->update_online_(now);
}

void AmisComponent::handle_reading_() {
  if (this->rejected_count_ > 0) {
    ESP_LOGI(this->tag_, "Frames accepted again (%" PRIu32 " rejected since the last message)", this->rejected_count_);
    this->rejected_count_ = 0;
  }
  const ::amis::Reading &r = this->reader_.reading();
  ESP_LOGV(this->tag_, "Reading: 1.8.0=%" PRIu32 " Wh 2.8.0=%" PRIu32 " Wh 1.7.0=%" PRIu32 " W 2.7.0=%" PRIu32 " W",
           r.energy_import_wh, r.energy_export_wh, r.power_import_w, r.power_export_w);
#ifdef USE_SENSOR
  auto pub = [&r](sensor::Sensor *s, ::amis::Reading::Field f, float v) {
    if (s != nullptr && r.has(f))
      s->publish_state(v);
  };
  pub(this->import_active_energy_, ::amis::Reading::kEnergyImport, r.energy_import_wh);
  pub(this->export_active_energy_, ::amis::Reading::kEnergyExport, r.energy_export_wh);
  pub(this->import_reactive_energy_, ::amis::Reading::kReactiveEnergyImport, r.reactive_energy_import_varh);
  pub(this->export_reactive_energy_, ::amis::Reading::kReactiveEnergyExport, r.reactive_energy_export_varh);
  pub(this->import_active_power_, ::amis::Reading::kPowerImport, r.power_import_w);
  pub(this->export_active_power_, ::amis::Reading::kPowerExport, r.power_export_w);
  pub(this->import_reactive_power_, ::amis::Reading::kReactivePowerImport, r.reactive_power_import_var);
  pub(this->export_reactive_power_, ::amis::Reading::kReactivePowerExport, r.reactive_power_export_var);
  pub(this->inkasso_, ::amis::Reading::kInkasso, r.inkasso);
  if (this->active_power_ != nullptr && r.has(::amis::Reading::kPowerImport) &&
      r.has(::amis::Reading::kPowerExport))
    this->active_power_->publish_state(r.power_balance_w());
#endif
  if (r.has(::amis::Reading::kTime) && r.time.valid) {
    const int64_t utc = r.time.to_unix_utc();
    this->last_meter_utc_ = utc;
    if (r.has(::amis::Reading::kEnergyImport))
      this->handle_demand_(DEMAND_IMPORT, utc, r.energy_import_wh);
    if (r.has(::amis::Reading::kEnergyExport))
      this->handle_demand_(DEMAND_EXPORT, utc, r.energy_export_wh);
  }
  this->handle_counter_(COUNTER_ENERGY_IMPORT, r.has(::amis::Reading::kEnergyImport), r.energy_import_wh);
  this->handle_counter_(COUNTER_ENERGY_EXPORT, r.has(::amis::Reading::kEnergyExport), r.energy_export_wh);
  this->handle_counter_(COUNTER_REACTIVE_ENERGY_IMPORT, r.has(::amis::Reading::kReactiveEnergyImport),
                        r.reactive_energy_import_varh);
  this->handle_counter_(COUNTER_REACTIVE_ENERGY_EXPORT, r.has(::amis::Reading::kReactiveEnergyExport),
                        r.reactive_energy_export_varh);
#ifdef USE_TEXT_SENSOR
  if (this->meter_time_ != nullptr && r.has(::amis::Reading::kTime) && r.time.valid) {
    // The meter runs on CET/CEST; the DST bit gives the offset.
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u+0%u:00", r.time.year, r.time.month, r.time.day,
             r.time.hour, r.time.minute, r.time.second, r.time.dst ? 2u : 1u);
    this->meter_time_->publish_state(buf);
  }
#endif
  this->set_status_("ok");
  this->update_online_(millis());
}

void AmisComponent::handle_counter_(Counter c, bool present, uint32_t value) {
  if (!present)
    return;
  const uint8_t bit = 1u << c;
  this->counter_value_[c] = value;
  this->counter_valid_ |= bit;
#ifdef USE_SENSOR
  if (this->since_boot_[c] != nullptr) {
    if (!(this->counter_have_base_ & bit)) {
      this->counter_base_[c] = value;
      this->counter_have_base_ |= bit;
    }
    // The meter counter only rises (libamis rejects older frames with the replay check); a smaller value would be a
    // new base, which Home Assistant (total_increasing) takes as a reset of the counter.
    if (value < this->counter_base_[c])
      this->counter_base_[c] = value;
    this->since_boot_[c]->publish_state(static_cast<float>(value - this->counter_base_[c]));
  }
#endif
#ifdef USE_TEXT_SENSOR
  if (this->exact_[c] != nullptr && (!(this->counter_exact_sent_ & bit) || this->counter_last_[c] != value)) {
    char buf[12];
    snprintf(buf, sizeof(buf), "%" PRIu32, value);
    this->exact_[c]->publish_state(buf);
    this->counter_last_[c] = value;
    this->counter_exact_sent_ |= bit;
  }
#endif
  (void) bit;
}

void AmisComponent::handle_demand_(DemandDirection d, int64_t utc, uint32_t wh) {
  if (!this->demand_enabled_[d])
    return;
  const uint8_t res = this->demand_[d].update(utc, wh);
  if (res & QuarterHourDemand::kQuarterDone)
    ESP_LOGD(this->tag_, "Quarter hour %s: %" PRIu32 " W", d == DEMAND_IMPORT ? "import" : "export",
             this->demand_[d].last_quarter_w());
  if (res & QuarterHourDemand::kStoreChanged) {
    DemandStore store = this->demand_[d].store();
    this->demand_pref_[d].save(&store);
    this->publish_demand_maxima_(d);
  }
#ifdef USE_SENSOR
  sensor::Sensor *running = this->demand_sensor_[d][DEMAND_RUNNING];
  if (running != nullptr) {
    const float w = this->demand_[d].running_w();
    if (!std::isnan(w) || !std::isnan(running->get_raw_state()))
      running->publish_state(w);
  }
#endif
}

void AmisComponent::publish_demand_maxima_(DemandDirection d) {
  const DemandStore &s = this->demand_[d].store();
  const DemandRecord *rec[2] = {&s.current, &s.previous};
  for (uint8_t v = DEMAND_MAX_CURRENT_MONTH; v <= DEMAND_MAX_PREVIOUS_MONTH; v++) {
    // month 0 = nothing known; a month without a finished quarter hour yet has 0 W and no time
#ifdef USE_SENSOR
    if (this->demand_sensor_[d][v] != nullptr)
      this->demand_sensor_[d][v]->publish_state(rec[v]->month != 0 ? static_cast<float>(rec[v]->watts) : NAN);
#endif
#ifdef USE_TEXT_SENSOR
    if (this->demand_time_[d][v] != nullptr && rec[v]->month != 0 && rec[v]->ts != 0)
      this->demand_time_[d][v]->publish_state(iso8601_local(rec[v]->ts));
#endif
  }
}

// Take over the maxima the meter reported in the billing data set: they include the quarter hours the computation
// missed (restart, IEC readout, gaps in the data) and the previous month after a fresh start.
void AmisComponent::merge_billed_demand_() {
  for (uint8_t d = 0; d < DEMAND_DIRECTIONS; d++) {
    if (!this->demand_enabled_[d])
      continue;
    if (this->last_meter_utc_ == 0) {
      ESP_LOGW(this->tag_, "No meter time yet, billed maxima not taken over");
      return;
    }
    uint8_t res = QuarterHourDemand::kNone;
    for (uint8_t h = 0; h < 2; h++) {
      const BilledDemand &b = this->billed_demand_[d][h];
      if (std::isnan(b.watts))
        continue;
      res |= this->demand_[d].merge_billed(this->last_meter_utc_, h, static_cast<uint32_t>(lroundf(b.watts)), b.ts);
    }
    if (res & QuarterHourDemand::kStoreChanged) {
      const DemandStore &s = this->demand_[d].store();
      ESP_LOGI(this->tag_, "Maximum demand %s from the meter: %" PRIu32 " W this month, %" PRIu32 " W previous month",
               d == DEMAND_IMPORT ? "import" : "export", s.current.watts, s.previous.watts);
      DemandStore store = s;
      this->demand_pref_[d].save(&store);
      this->publish_demand_maxima_(static_cast<DemandDirection>(d));
    }
  }
}

// A wrong key or a meter clock set back rejects every frame, once per second: warn when the error changes, else at
// most once a minute with the number of rejected frames in between.
void AmisComponent::handle_rejected_(uint32_t now) {
  const ::amis::Error e = this->reader_.last_error();
  const char *err = ::amis::error_str(e);
  this->set_status_(err);
  const bool changed = this->rejected_count_ == 0 || e != this->rejected_error_;
  if (changed || now - this->rejected_log_ms_ >= REJECTED_LOG_INTERVAL_MS) {
    if (!changed && this->rejected_count_ > 1) {
      ESP_LOGW(this->tag_, "Frame rejected: %s (%" PRIu32 " frames since the last message)", err,
               this->rejected_count_);
    } else {
      ESP_LOGW(this->tag_, "Frame rejected: %s", err);
    }
    this->rejected_error_ = e;
    this->rejected_log_ms_ = now;
    this->rejected_count_ = 0;
  }
  this->rejected_count_++;
}

void AmisComponent::update_online_(uint32_t now) {
  if (this->online_state_ >= 0 && now - this->last_online_check_ms_ < 500)
    return;
  this->last_online_check_ms_ = now;
  const bool online = this->reader_.online(now, this->online_timeout_ms_);
  if (this->online_state_ == static_cast<int8_t>(online))
    return;
  this->online_state_ = online;
#ifdef USE_BINARY_SENSOR
  if (this->online_ != nullptr)
    this->online_->publish_state(online);
#endif
  if (!online && this->last_status_ == "ok")
    this->set_status_("no data");
}

void AmisComponent::set_status_(const std::string &status) {
  if (status == this->last_status_)
    return;
  this->last_status_ = status;
#ifdef USE_TEXT_SENSOR
  if (this->status_ != nullptr)
    this->status_->publish_state(status);
#endif
}

// ---- IEC 62056-21 readout ----

// Does a data line with the code line_obis belong to the billing entry (obis, history)? The current value carries the
// plain code ("1.6.0"), the historic values the code plus '*' (or '&' after a manual reset) and the reset count
// ("1.6.0*73"), newest first. seen counts the historic values of the code in the running readout.
static bool billing_match(const char *line_obis, const char *obis, uint8_t history, uint8_t *seen) {
  const size_t n = strlen(obis);
  if (strncmp(line_obis, obis, n) != 0)
    return false;
  if (line_obis[n] == '\0')
    return history == 0;
  if (line_obis[n] != '*' && line_obis[n] != '&')
    return false;
  if (*seen < 255)
    (*seen)++;
  return *seen == history;
}

// Day of the week, 0 = Sunday (Sakamoto)
[[maybe_unused]] static int weekday(int y, int m, int d) {
  static const int T[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (m < 3)
    y -= 1;
  return (y + y / 4 - y / 100 + y / 400 + T[m - 1] + d) % 7;
}

// Is a local time in Austria summer time (CEST)? From the last Sunday in March 02:00 CET to the last Sunday in
// October 03:00 CEST; the hour that occurs twice in October counts as CET.
[[maybe_unused]] static bool is_cest(int y, int m, int d, int h) {
  if (m < 3 || m > 10)
    return false;
  if (m > 3 && m < 10)
    return true;
  const int last_sunday = 31 - weekday(y, m, 31);
  if (m == 3)
    return d > last_sunday || (d == last_sunday && h >= 2);
  return d < last_sunday || (d == last_sunday && h < 2);
}

// Meter time stamp "26-11-21 12:00" (or "2611211200", with optional seconds) -> year, month, day, hour, minute,
// second; false if it is not a valid date ("00-00-00 00:00" = none).
static bool parse_iec_time(const char *s, int v[6]) {
  int digits = 0;
  for (int i = 0; i < 6; i++)
    v[i] = 0;
  for (; *s != '\0' && digits < 12; s++) {
    if (*s >= '0' && *s <= '9') {
      v[digits / 2] = v[digits / 2] * 10 + (*s - '0');
      digits++;
    }
  }
  if (digits != 10 && digits != 12)
    return false;
  v[0] += 2000;
  return v[1] >= 1 && v[1] <= 12 && v[2] >= 1 && v[2] <= 31 && v[3] <= 23 && v[4] <= 59 && v[5] <= 59;
}

// Meter time stamp -> "2026-11-21T12:00:00+01:00", empty if it is not a valid date. The meter sends local time
// without a DST flag, so the offset follows the rules.
[[maybe_unused]] static std::string iec_time_to_iso(const char *s) {
  int v[6];
  if (!parse_iec_time(s, v))
    return std::string();
  const int y = v[0], mo = v[1], d = v[2], h = v[3], mi = v[4], se = v[5];
  char buf[64];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d+0%d:00", y, mo, d, h, mi, se, is_cest(y, mo, d, h) ? 2 : 1);
  return buf;
}

bool AmisComponent::start_iec_(::amis::IecReader::Mode mode) {
  if (this->is_failed())
    return false;
  if (this->iec_.active()) {
    ESP_LOGW(this->tag_, "An IEC readout is already running");
    return false;
  }
  const bool billing = mode == ::amis::IecReader::Mode::kReadout;
  ESP_LOGI(this->tag_,
           "Starting IEC 62056-21 %s (%s); no M-Bus values meanwhile and up to ~1 min afterwards, until the meter "
           "resumes",
           billing ? "readout of the billing data set" : "identification",
           billing ? "takes several minutes, ~7 min at 300 Bd" : "takes ~10-15 s");
  this->iec_mode_ = mode;
  this->iec_fallbacks_seen_ = 0;
  this->last_error_.clear();
#ifdef USE_SENSOR
  for (auto &b : this->billing_sensors_) {
    b.pending = NAN;
    b.seen = 0;
  }
#endif
#ifdef USE_TEXT_SENSOR
  for (auto &b : this->billing_timestamps_) {
    b.pending.clear();
    b.seen = 0;
  }
#endif
  for (auto &dir : this->billed_demand_) {
    for (auto &b : dir)
      b = BilledDemand{NAN, 0, 0};
  }
  this->set_status_(billing ? "IEC readout running" : "IEC identification running");
  this->handle_iec_(this->iec_.begin(mode, millis()));
  return true;
}

void AmisComponent::abort_iec() {
  if (!this->iec_.active())
    return;
  ESP_LOGW(this->tag_, "IEC readout aborted");
  this->iec_.abort();
  this->last_error_ = "aborted";
  this->finish_iec_(false);
}

void AmisComponent::set_uart_(uint32_t baud, uint8_t data_bits) {
  this->parent_->set_baud_rate(baud);
  this->parent_->set_data_bits(data_bits);
  this->parent_->set_parity(uart::UART_CONFIG_PARITY_EVEN);
  this->parent_->set_stop_bits(1);
  this->parent_->load_settings(false);
  this->discard_input_();
}

void AmisComponent::discard_input_() {
  uint8_t byte;
  while (this->available() && this->read_byte(&byte)) {
  }
}

void AmisComponent::handle_iec_(uint8_t a) {
  if (a & ::amis::IecReader::kSend) {
    size_t n;
    const uint8_t *d = this->iec_.tx(&n);
    this->write_array(d, n);
    // Rule of libamis: send first, then switch the baud rate. The flush blocks for the time on the line
    // (up to ~200 ms at 300 Bd), only when a switch follows.
    if (a & (::amis::IecReader::kSetSerial | ::amis::IecReader::kDone | ::amis::IecReader::kFailed))
      this->flush();
  }
  if ((a & ::amis::IecReader::kSetSerial) && this->iec_.fallbacks() != this->iec_fallbacks_seen_) {
    this->iec_fallbacks_seen_ = this->iec_.fallbacks();
    ESP_LOGW(this->tag_, "Nothing readable at %" PRIu32 " Bd: break, starting over at a lower rate",
             ::amis::IecReader::baud_for_char(this->iec_.data_baud_char()));
  }
  if (a & ::amis::IecReader::kSetSerial) {
    ESP_LOGD(this->tag_, "UART -> %" PRIu32 " Bd 7E1", this->iec_.baud());
    this->set_uart_(this->iec_.baud(), 7);
  }
  if (a & ::amis::IecReader::kRawLine)
    ESP_LOGD(this->tag_, "IEC: %s%s", this->iec_.raw_line(), this->iec_.raw_line_truncated() ? " (truncated)" : "");
  if (a & ::amis::IecReader::kLine) {
    const ::amis::IecLine &l = this->iec_.line();
#ifdef USE_SENSOR
    for (auto &b : this->billing_sensors_) {
      if (billing_match(l.obis, b.obis.c_str(), b.history, &b.seen)) {
        char *end = nullptr;
        const float v = strtof(l.value, &end);
        b.pending = (end != l.value) ? v : NAN;
      }
    }
#endif
#ifdef USE_TEXT_SENSOR
    for (auto &b : this->billing_timestamps_) {
      if (billing_match(l.obis, b.obis.c_str(), b.history, &b.seen))
        b.pending = iec_time_to_iso(l.extra);
    }
#endif
    static const char *const DEMAND_OBIS[DEMAND_DIRECTIONS] = {"1.6.0", "2.6.0"};
    for (uint8_t d = 0; d < DEMAND_DIRECTIONS; d++) {
      for (uint8_t h = 0; h < 2; h++) {
        BilledDemand &b = this->billed_demand_[d][h];
        if (!this->demand_enabled_[d] || !billing_match(l.obis, DEMAND_OBIS[d], h, &b.seen))
          continue;
        char *end = nullptr;
        const float v = strtof(l.value, &end);
        if (end == l.value || std::isnan(v) || v < 0)
          continue;
        // kW (the historic values come without a unit); W just in case
        b.watts = strcmp(l.unit, "W") == 0 ? v : v * 1000.0f;
        int t[6];
        b.ts = parse_iec_time(l.extra, t)
                   ? static_cast<uint32_t>(utc_from_local(t[0], t[1], t[2], t[3], t[4], t[5]))
                   : 0;
      }
    }
    for (auto *t : this->iec_line_triggers_)
      t->trigger(l.obis, l.value, l.unit, l.extra);
  }
  if (a & ::amis::IecReader::kDone) {
    this->finish_iec_(true);
  } else if (a & ::amis::IecReader::kFailed) {
    this->last_error_ = ::amis::error_str(this->iec_.error());
    if (this->iec_.meter_error()[0] != 0)
      this->last_error_ += std::string(" ") + this->iec_.meter_error();
    this->finish_iec_(false);
  }
}

void AmisComponent::finish_iec_(bool success) {
  // back to the M-Bus customer interface
  this->set_uart_(MBUS_BAUD, 8);
  this->reader_.reset();

  // Two numbers: the identification is the manufacturer number (serial_number sensor, after every readout, also shown
  // by the original AMIS reader); 0.0.0 of the data set is the grid operator's inventory number, which the legend on
  // the meter calls "Serialnummer" (inventory_number sensor, billing readout only).
  const std::string serial = this->iec_.manufacturer_number();
  const std::string inventory = this->iec_.inventory_number();
  if (success) {
    const bool billing = this->iec_mode_ == ::amis::IecReader::Mode::kReadout;
    ESP_LOGI(this->tag_, "IEC %s done: manufacturer %s, manufacturer number %s%s", billing ? "readout" : "identification",
             this->iec_.manufacturer(), serial.c_str(),
             billing ? (this->iec_.verified() ? ", block check ok" : ", no block check (sent without STX)") : "");
    if (billing)
      ESP_LOGI(this->tag_, "Data rate %" PRIu32 " Bd%s", this->iec_data_baud(),
               this->iec_.fallbacks() ? " (after falling back from a faster rate)" : "");
    if (billing && !inventory.empty())
      ESP_LOGI(this->tag_, "Inventory number (0.0.0): %s", inventory.c_str());
    if (billing)
      this->merge_billed_demand_();
#ifdef USE_TEXT_SENSOR
    if (this->serial_number_ != nullptr && !serial.empty())
      this->serial_number_->publish_state(serial);
    if (billing && this->inventory_number_ != nullptr && !inventory.empty())
      this->inventory_number_->publish_state(inventory);
    if (billing) {
      for (auto &b : this->billing_timestamps_) {
        if (b.pending.empty())
          ESP_LOGW(this->tag_, "Time stamp of billing value %s (history %u) not found", b.obis.c_str(), b.history);
        else
          b.sensor->publish_state(b.pending);
      }
    }
#endif
#ifdef USE_SENSOR
    if (billing) {
      for (auto &b : this->billing_sensors_) {
        if (std::isnan(b.pending))
          ESP_LOGW(this->tag_, "Billing value %s (history %u) not found in the data set", b.obis.c_str(), b.history);
        else
          b.sensor->publish_state(b.pending);
      }
    }
#endif
    this->set_status_("IEC done, waiting for meter");
  } else {
    ESP_LOGW(this->tag_, "IEC readout failed: %s", this->last_error_.c_str());
    this->set_status_("IEC failed: " + this->last_error_);
  }
  // The meter resumes M-Bus after it finds the reading head again (search mode, up to ~1 min).
  this->online_state_ = -1;
  for (auto *t : this->iec_finished_triggers_)
    t->trigger(success, serial, success ? std::string() : this->last_error_);
}

}  // namespace amis_meter
}  // namespace esphome
