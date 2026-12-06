// SPDX-License-Identifier: MIT
// Quarter-hour demand from the energy counter: the average power of each quarter hour (energy difference between
// two quarter-hour boundaries of the meter clock, times 4) and its maximum in the current and the previous month.
// Plain C++ without ESPHome, so it can be tested on a PC.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>

namespace esphome {
namespace amis_meter {

// Local time in Austria (CET/CEST)
struct LocalTime {
  int year, month, day, hour, minute, second;
  bool dst;
};
LocalTime local_time_from_utc(int64_t utc);
// Local time in Austria -> UTC seconds. The hour that occurs twice in October counts as CET, a time in the hour
// skipped in March as CEST.
int64_t utc_from_local(int year, int month, int day, int hour, int minute, int second);
// "2026-11-28T17:45:00+01:00"
std::string iso8601_local(int64_t utc);

// One monthly maximum. month = YYMM (2611 = November 2026), 0 = none. ts = start of the quarter hour (UTC seconds).
struct DemandRecord {
  uint16_t month;
  uint32_t watts;
  uint32_t ts;
};

// What is kept across restarts
struct DemandStore {
  uint8_t version;
  DemandRecord current;
  DemandRecord previous;
};

// __init__.py reserves 28 bytes per store on the ESP8266
static_assert(sizeof(DemandStore) == 28, "update the reservation in __init__.py");

class QuarterHourDemand {
 public:
  static constexpr uint8_t kStoreVersion = 1;
  // The reading that closes a quarter hour (the first one after the boundary) and the one that opens it must come
  // within this many seconds after the boundary, otherwise the quarter hour is not evaluated.
  static constexpr uint32_t kBoundaryToleranceS = 10;

  enum Result : uint8_t {
    kNone = 0,
    kQuarterDone = 1 << 0,  // last_quarter_w() holds the average power of the quarter hour that just ended
    kStoreChanged = 1 << 1,  // store() changed (new maximum or new month): save it and publish the maxima
  };

  QuarterHourDemand() { this->clear_store_(); }

  // Restored data; an unknown version is discarded
  void set_store(const DemandStore &s) {
    if (s.version == kStoreVersion)
      this->store_ = s;
  }
  const DemandStore &store() const { return this->store_; }

  // One reading: meter time (UTC seconds, from the meter clock) and the energy counter (Wh).
  uint8_t update(int64_t utc, uint32_t wh);

  // A maximum the meter reports itself (billing data set, 1.6.0 / 2.6.0): history 0 = the current month, 1 = the
  // previous month, now = the meter time (UTC seconds) that decides which month is the current one, ts = the time
  // stamp of the maximum as the meter reports it (UTC seconds, 0 = none). It replaces the stored maximum of that
  // month when it is higher or when none is stored, because quarter hours missed by the computation (restart, IEC
  // readout, gaps) are in the meter's value. Returns kStoreChanged when the store changed.
  uint8_t merge_billed(int64_t now, uint8_t history, uint32_t watts, uint32_t ts);

  // Average power of the running quarter hour so far, scaled to the full quarter hour: (energy since the boundary)
  // x 4. At the end of the quarter hour it equals its demand. NAN until the first full quarter hour starts.
  float running_w() const;
  uint32_t last_quarter_w() const { return this->last_quarter_w_; }

 private:
  void clear_store_();
  bool roll_month_(uint16_t month);
  bool record_(uint32_t quarter_start, uint32_t watts);

  DemandStore store_;
  bool have_start_{false};
  bool start_ok_{false};  // the start value was taken right after the boundary
  int64_t start_quarter_{0};
  uint32_t start_wh_{0};
  uint32_t last_wh_{0};
  uint32_t last_quarter_w_{0};
};

}  // namespace amis_meter
}  // namespace esphome
