// Host tests for the quarter-hour demand logic: make -C tests/host
#include <cmath>
#include <cstdio>
#include <string>

#include "../../components/amis/demand.h"

using esphome::amis_meter::iso8601_local;
using esphome::amis_meter::QuarterHourDemand;
using esphome::amis_meter::utc_from_local;

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                               \
  do {                                                            \
    g_checks++;                                                   \
    if (!(cond)) {                                                \
      g_fail++;                                                   \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
    }                                                             \
  } while (0)
#define CHECK_STR(a, b)                                                                              \
  do {                                                                                               \
    g_checks++;                                                                                      \
    if (std::string(a) != std::string(b)) {                                                          \
      g_fail++;                                                                                      \
      printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, std::string(a).c_str(), b);    \
    }                                                                                                \
  } while (0)

// UTC seconds of a UTC date/time
static int64_t utc(int y, int mo, int d, int h, int mi, int s = 0) {
  y -= mo <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (era * 146097 + doe - 719468) * 86400 + h * 3600 + mi * 60 + s;
}

// A meter that draws a constant power; one reading per second
struct Meter {
  double wh;
  double watts;
  uint32_t counter() const { return static_cast<uint32_t>(wh); }
  void run(QuarterHourDemand &d, int64_t from, int64_t to, int *done = nullptr, int *changed = nullptr) {
    for (int64_t t = from; t < to; t++) {
      const uint8_t r = d.update(t, this->counter());
      if (done && (r & QuarterHourDemand::kQuarterDone)) (*done)++;
      if (changed && (r & QuarterHourDemand::kStoreChanged)) (*changed)++;
      this->wh += this->watts / 3600.0;
    }
  }
};

static void test_local_time() {
  CHECK_STR(iso8601_local(utc(2026, 11, 28, 16, 45)), "2026-11-28T17:45:00+01:00");
  CHECK_STR(iso8601_local(utc(2026, 7, 1, 10, 0)), "2026-07-01T12:00:00+02:00");
  // summer time starts 2026-03-29 01:00 UTC, ends 2026-10-25 01:00 UTC
  CHECK_STR(iso8601_local(utc(2026, 3, 29, 0, 59, 59)), "2026-03-29T01:59:59+01:00");
  CHECK_STR(iso8601_local(utc(2026, 3, 29, 1, 0)), "2026-03-29T03:00:00+02:00");
  CHECK_STR(iso8601_local(utc(2026, 10, 25, 0, 59, 59)), "2026-10-25T02:59:59+02:00");
  CHECK_STR(iso8601_local(utc(2026, 10, 25, 1, 0)), "2026-10-25T02:00:00+01:00");
  CHECK_STR(iso8601_local(utc(2026, 12, 31, 23, 30)), "2027-01-01T00:30:00+01:00");
  CHECK_STR(iso8601_local(utc(2028, 2, 29, 12, 0)), "2028-02-29T13:00:00+01:00");
}

static void test_quarter_hours() {
  QuarterHourDemand d;
  Meter m{1000000, 2000};
  int done = 0;
  // start in the middle of a quarter hour: that one is not evaluated
  const int64_t t0 = utc(2026, 11, 2, 10, 7, 30);
  m.run(d, t0, utc(2026, 11, 2, 10, 15), &done);
  CHECK(done == 0);
  CHECK(std::isnan(d.running_w()));
  // the next ones are
  m.run(d, utc(2026, 11, 2, 10, 15), utc(2026, 11, 2, 10, 15, 1), &done);
  CHECK(done == 0);
  CHECK(d.running_w() == 0);
  m.run(d, utc(2026, 11, 2, 10, 15, 1), utc(2026, 11, 2, 10, 30, 1), &done);
  CHECK(done == 1);
  CHECK(d.last_quarter_w() >= 1996 && d.last_quarter_w() <= 2004);  // 500 Wh +- 1 Wh counter resolution, x 4
  CHECK(d.store().current.month == 2611);
  CHECK(d.store().current.watts == d.last_quarter_w());
  CHECK_STR(iso8601_local(d.store().current.ts), "2026-11-02T11:15:00+01:00");
  // running value half way through the next quarter hour: about 250 Wh x 4
  m.run(d, utc(2026, 11, 2, 10, 30, 1), utc(2026, 11, 2, 10, 37, 31));
  CHECK(d.running_w() >= 992 && d.running_w() <= 1008);
}

static void test_maximum_and_months() {
  QuarterHourDemand d;
  Meter m{5000000, 1000};
  int changed = 0;
  m.run(d, utc(2026, 11, 30, 21, 0), utc(2026, 11, 30, 21, 30));
  m.watts = 4000;  // high quarter hour 21:30-21:45 UTC = 22:30 local
  m.run(d, utc(2026, 11, 30, 21, 30), utc(2026, 11, 30, 21, 45));
  m.watts = 500;
  m.run(d, utc(2026, 11, 30, 21, 45), utc(2026, 11, 30, 22, 45));
  CHECK(d.store().current.month == 2611);
  CHECK(d.store().current.watts >= 3996 && d.store().current.watts <= 4004);
  CHECK_STR(iso8601_local(d.store().current.ts), "2026-11-30T22:30:00+01:00");
  // the last quarter hour of November (23:45-24:00 local) still belongs to November
  m.watts = 6000;
  m.run(d, utc(2026, 11, 30, 22, 45), utc(2026, 11, 30, 23, 0), nullptr, &changed);
  CHECK(changed == 0);
  m.watts = 300;
  m.run(d, utc(2026, 11, 30, 23, 0), utc(2026, 11, 30, 23, 0, 5), nullptr, &changed);
  CHECK(changed == 1);  // new maximum and new month in the same reading
  CHECK(d.store().previous.month == 2611);
  CHECK(d.store().previous.watts >= 5996 && d.store().previous.watts <= 6004);
  CHECK_STR(iso8601_local(d.store().previous.ts), "2026-11-30T23:45:00+01:00");
  CHECK(d.store().current.month == 2612);
  CHECK(d.store().current.ts == 0);
  // December
  m.run(d, utc(2026, 11, 30, 23, 0, 5), utc(2026, 12, 1, 0, 0, 5));
  CHECK(d.store().current.month == 2612);
  CHECK(d.store().current.watts >= 296 && d.store().current.watts <= 304);

  // restart: the stored data comes back, the first quarter hour after the restart is skipped
  QuarterHourDemand d2;
  d2.set_store(d.store());
  CHECK(d2.store().previous.month == 2611);
  int done = 0;
  m.run(d2, utc(2026, 12, 1, 3, 3), utc(2026, 12, 1, 3, 30, 1), &done);
  CHECK(done == 1);  // only 03:15-03:30
  // a whole month without data: the previous month is unknown
  m.run(d2, utc(2027, 2, 3, 8, 0), utc(2027, 2, 3, 8, 15, 1));
  CHECK(d2.store().current.month == 2702);
  CHECK(d2.store().previous.month == 0);
  // the meter clock goes back to January: ignored
  done = 0;
  m.run(d2, utc(2027, 1, 20, 8, 0), utc(2027, 1, 20, 8, 15, 1), &done);
  CHECK(done == 1);
  CHECK(d2.store().current.month == 2702);
}

static void test_gaps() {
  QuarterHourDemand d;
  Meter m{100, 2000};
  int done = 0;
  m.run(d, utc(2026, 11, 2, 10, 0), utc(2026, 11, 2, 10, 14, 50), &done);
  // no data for 30 s across the boundary: the reading closing 10:00-10:15 comes 20 s late, so that quarter hour and
  // the next one (it did not start at its boundary) are skipped
  m.wh += 2000 * 30 / 3600.0;
  m.run(d, utc(2026, 11, 2, 10, 15, 20), utc(2026, 11, 2, 10, 45, 1), &done);
  CHECK(done == 1);  // only 10:30-10:45
  // a reading 5 s after the boundary still counts
  done = 0;
  m.run(d, utc(2026, 11, 2, 10, 45, 1), utc(2026, 11, 2, 10, 59, 58), &done);
  m.wh += 2000 * 7 / 3600.0;
  m.run(d, utc(2026, 11, 2, 11, 0, 5), utc(2026, 11, 2, 11, 0, 6), &done);
  CHECK(done == 1);
  // a skipped quarter hour (jump of more than one) is not evaluated
  done = 0;
  m.run(d, utc(2026, 11, 2, 11, 30, 2), utc(2026, 11, 2, 11, 30, 3), &done);
  CHECK(done == 0);
  // a store with another version is not taken
  esphome::amis_meter::DemandStore s{};
  s.version = 99;
  s.current.month = 2611;
  QuarterHourDemand d3;
  d3.set_store(s);
  CHECK(d3.store().current.month == 0);
}

static void test_utc_from_local() {
  CHECK(utc_from_local(2026, 11, 21, 12, 0, 0) == utc(2026, 11, 21, 11, 0));
  CHECK(utc_from_local(2026, 7, 1, 12, 0, 0) == utc(2026, 7, 1, 10, 0));
  // last hour before summer time, first hour after it; the skipped hour 02:xx counts as CEST
  CHECK(utc_from_local(2026, 3, 29, 1, 59, 59) == utc(2026, 3, 29, 0, 59, 59));
  CHECK(utc_from_local(2026, 3, 29, 3, 0, 0) == utc(2026, 3, 29, 1, 0));
  // the hour that occurs twice in October counts as CET (as for the billing time stamps)
  CHECK(utc_from_local(2026, 10, 25, 1, 59, 0) == utc(2026, 10, 24, 23, 59));
  CHECK(utc_from_local(2026, 10, 25, 2, 30, 0) == utc(2026, 10, 25, 1, 30));
  CHECK(utc_from_local(2026, 10, 25, 3, 0, 0) == utc(2026, 10, 25, 2, 0));
  // round trip
  for (int64_t t = utc(2026, 1, 1, 0, 0); t < utc(2027, 1, 1, 0, 0); t += 3600 * 7 + 13) {
    const auto lt = esphome::amis_meter::local_time_from_utc(t);
    const int64_t back = utc_from_local(lt.year, lt.month, lt.day, lt.hour, lt.minute, lt.second);
    if (lt.month == 10 && lt.day == 25 && lt.hour == 2 && lt.dst)
      CHECK(back == t + 3600);  // ambiguous hour: read as CET
    else
      CHECK(back == t);
  }
}

static void test_merge_billed() {
  using esphome::amis_meter::DemandStore;
  const int64_t now = utc(2026, 12, 6, 18, 18);  // 19:18 CET
  const uint32_t ts_cur = static_cast<uint32_t>(utc(2026, 12, 4, 15, 30));
  const uint32_t ts_prev = static_cast<uint32_t>(utc(2026, 11, 21, 11, 0));

  // fresh start: nothing stored, the meter knows both months
  QuarterHourDemand d;
  CHECK(d.merge_billed(now, 0, 2972, ts_cur) == QuarterHourDemand::kStoreChanged);
  CHECK(d.merge_billed(now, 1, 4647, ts_prev) == QuarterHourDemand::kStoreChanged);
  CHECK(d.store().current.month == 2612 && d.store().current.watts == 2972 && d.store().current.ts == ts_cur);
  CHECK(d.store().previous.month == 2611 && d.store().previous.watts == 4647 && d.store().previous.ts == ts_prev);
  // the same values again: nothing changes
  CHECK(d.merge_billed(now, 0, 2972, ts_cur) == QuarterHourDemand::kNone);
  CHECK(d.merge_billed(now, 1, 4647, ts_prev) == QuarterHourDemand::kNone);
  // a lower billed value does not replace a higher computed one
  CHECK(d.merge_billed(now, 0, 2000, ts_cur) == QuarterHourDemand::kNone);
  CHECK(d.store().current.watts == 2972);
  // history 2 and more are ignored
  CHECK(d.merge_billed(now, 2, 9999, ts_prev) == QuarterHourDemand::kNone);

  // computed maximum lower than billed (a quarter hour was missed): billed wins, then the computation goes on
  QuarterHourDemand e;
  Meter m{1000, 3600};  // 1 Wh per second
  m.run(e, utc(2026, 12, 6, 17, 0), utc(2026, 12, 6, 17, 15, 1));
  CHECK(e.store().current.watts == 3600);
  CHECK(e.merge_billed(now, 0, 4000, ts_cur) == QuarterHourDemand::kStoreChanged);
  CHECK(e.store().current.watts == 4000 && e.store().current.ts == ts_cur);
  m.watts = 7200;
  m.run(e, utc(2026, 12, 6, 17, 15, 1), utc(2026, 12, 6, 17, 30, 1));
  CHECK(e.store().current.watts == 7196);  // the first second of the quarter hour still ran at 3600 W
  CHECK(e.store().current.ts == static_cast<uint32_t>(utc(2026, 12, 6, 17, 15)));

  // the stored previous month is older (December stored in February): replaced by the billed January
  QuarterHourDemand f;
  DemandStore st{};
  st.version = QuarterHourDemand::kStoreVersion;
  st.current = {2612, 3000, static_cast<uint32_t>(utc(2026, 12, 10, 8, 0))};
  f.set_store(st);
  const int64_t feb = utc(2027, 2, 3, 9, 0);
  CHECK(f.merge_billed(feb, 1, 2500, static_cast<uint32_t>(utc(2027, 1, 7, 7, 0))) == QuarterHourDemand::kStoreChanged);
  CHECK(f.store().current.month == 2702 && f.store().current.watts == 0);
  CHECK(f.store().previous.month == 2701 && f.store().previous.watts == 2500);

  // a meter clock older than the stored month changes nothing
  QuarterHourDemand g;
  g.set_store(st);
  CHECK(g.merge_billed(utc(2026, 11, 30, 9, 0), 0, 5000, ts_prev) == QuarterHourDemand::kNone);
  CHECK(g.store().current.month == 2612 && g.store().current.watts == 3000);

  // no export this month: 0 W without time stamp is taken, the time stays unknown
  QuarterHourDemand x;
  CHECK(x.merge_billed(now, 0, 0, 0) == QuarterHourDemand::kStoreChanged);
  CHECK(x.store().current.month == 2612 && x.store().current.watts == 0 && x.store().current.ts == 0);
  CHECK(x.merge_billed(now, 1, 29, static_cast<uint32_t>(utc(2026, 11, 3, 11, 15))) == QuarterHourDemand::kStoreChanged);
  CHECK(x.store().previous.watts == 29);
}

int main() {
  test_local_time();
  test_quarter_hours();
  test_maximum_and_months();
  test_gaps();
  test_utc_from_local();
  test_merge_billed();
  printf("%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
