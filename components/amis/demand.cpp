// SPDX-License-Identifier: MIT
#include "demand.h"

#include <cstdio>
#include <cstring>

namespace esphome {
namespace amis_meter {

// Days since 1970-01-01 for a date in the proleptic Gregorian calendar, and back (Howard Hinnant's algorithms)
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

static void civil_from_days(int64_t z, int *y, int *m, int *d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  *m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  *y = static_cast<int>(static_cast<int64_t>(yoe) + era * 400 + (*m <= 2));
}

// UTC seconds of the last Sunday of a month, 01:00 UTC (EU summer time changes at that instant)
static int64_t last_sunday_0100_utc(int year, unsigned month) {
  const int64_t last = days_from_civil(year, month, 31);  // March and October have 31 days
  const int64_t weekday = ((last % 7) + 11) % 7;          // 1970-01-01 was a Thursday; 0 = Sunday
  return (last - weekday) * 86400 + 3600;
}

LocalTime local_time_from_utc(int64_t utc) {
  int y, m, d;
  civil_from_days((utc >= 0 ? utc : utc - 86399) / 86400, &y, &m, &d);
  const bool dst = utc >= last_sunday_0100_utc(y, 3) && utc < last_sunday_0100_utc(y, 10);
  const int64_t local = utc + (dst ? 7200 : 3600);
  int64_t days = (local >= 0 ? local : local - 86399) / 86400;
  int64_t secs = local - days * 86400;
  LocalTime t{};
  civil_from_days(days, &t.year, &t.month, &t.day);
  t.hour = static_cast<int>(secs / 3600);
  t.minute = static_cast<int>(secs / 60 % 60);
  t.second = static_cast<int>(secs % 60);
  t.dst = dst;
  return t;
}

int64_t utc_from_local(int year, int month, int day, int hour, int minute, int second) {
  const int64_t local = days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 +
                        hour * 3600 + minute * 60 + second;
  const int64_t cet = local - 3600;
  if (!local_time_from_utc(cet).dst)
    return cet;
  return local - 7200;
}

std::string iso8601_local(int64_t utc) {
  const LocalTime t = local_time_from_utc(utc);
  char buf[64];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d+0%d:00", t.year, t.month, t.day, t.hour, t.minute,
           t.second, t.dst ? 2 : 1);
  return buf;
}

static uint16_t month_key(int64_t utc) {
  const LocalTime t = local_time_from_utc(utc);
  return static_cast<uint16_t>((t.year - 2000) * 100 + t.month);
}

static uint16_t next_month(uint16_t yymm) { return yymm % 100 == 12 ? yymm - 11 + 100 : yymm + 1; }
static uint16_t previous_month(uint16_t yymm) { return yymm % 100 == 1 ? yymm - 100 + 11 : yymm - 1; }

void QuarterHourDemand::clear_store_() {
  memset(&this->store_, 0, sizeof(this->store_));
  this->store_.version = kStoreVersion;
}

// Start a new month: the maximum of the month before becomes the previous one (none if months were skipped).
// A month older than the stored one is ignored (meter clock set back).
bool QuarterHourDemand::roll_month_(uint16_t month) {
  DemandRecord &cur = this->store_.current;
  if (cur.month == month || (cur.month != 0 && month < cur.month))
    return false;
  if (cur.month != 0 && next_month(cur.month) == month) {
    this->store_.previous = cur;
  } else {
    this->store_.previous = DemandRecord{0, 0, 0};
  }
  this->store_.current = DemandRecord{month, 0, 0};
  return true;
}

bool QuarterHourDemand::record_(uint32_t quarter_start, uint32_t watts) {
  const uint16_t month = month_key(quarter_start);
  bool changed = this->roll_month_(month);
  DemandRecord &cur = this->store_.current;
  if (cur.month != month)
    return changed;  // older than the stored month
  if (cur.ts == 0 || watts > cur.watts) {
    cur.watts = watts;
    cur.ts = quarter_start;
    changed = true;
  }
  return changed;
}

uint8_t QuarterHourDemand::update(int64_t utc, uint32_t wh) {
  uint8_t res = kNone;
  const int64_t quarter = (utc >= 0 ? utc : utc - 899) / 900;
  const uint32_t into = static_cast<uint32_t>(utc - quarter * 900);
  if (this->have_start_ && quarter != this->start_quarter_) {
    // A quarter hour ended. It counts only if this reading is the first of the next quarter hour, close to the
    // boundary, and the quarter hour also started at its boundary.
    if (quarter == this->start_quarter_ + 1 && this->start_ok_ && into <= kBoundaryToleranceS &&
        wh >= this->start_wh_) {
      this->last_quarter_w_ = (wh - this->start_wh_) * 4;
      res |= kQuarterDone;
      if (this->record_(static_cast<uint32_t>(this->start_quarter_ * 900), this->last_quarter_w_))
        res |= kStoreChanged;
    }
    this->have_start_ = false;
  }
  // also start a new month when no quarter hour could be evaluated
  if (this->roll_month_(month_key(utc)))
    res |= kStoreChanged;
  if (!this->have_start_) {
    this->have_start_ = true;
    this->start_quarter_ = quarter;
    this->start_wh_ = wh;
    this->start_ok_ = into <= kBoundaryToleranceS;
  }
  this->last_wh_ = wh;
  return res;
}

uint8_t QuarterHourDemand::merge_billed(int64_t now, uint8_t history, uint32_t watts, uint32_t ts) {
  if (history > 1)
    return kNone;
  const uint16_t now_month = month_key(now);
  bool changed = this->roll_month_(now_month);
  if (this->store_.current.month != now_month)
    return changed ? kStoreChanged : kNone;  // the meter clock is older than the stored month
  DemandRecord &r = history == 0 ? this->store_.current : this->store_.previous;
  const uint16_t month = history == 0 ? now_month : previous_month(now_month);
  if (r.month != month) {
    r = DemandRecord{month, 0, 0};
    changed = true;
  }
  if (r.ts == 0 || watts > r.watts) {
    if (r.watts != watts || r.ts != ts)
      changed = true;
    r.watts = watts;
    r.ts = ts;
  }
  return changed ? kStoreChanged : kNone;
}

float QuarterHourDemand::running_w() const {
  if (!this->have_start_ || !this->start_ok_ || this->last_wh_ < this->start_wh_)
    return NAN;
  return static_cast<float>((this->last_wh_ - this->start_wh_) * 4);
}

}  // namespace amis_meter
}  // namespace esphome
