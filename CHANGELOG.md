# Changelog

## 0.4.0 (2026-12-13)

- "Frame rejected" warnings are rate-limited: a wrong key or a meter clock set back rejects every frame, so the
  log now warns when the error changes and else once a minute with the number of rejected frames, and says when
  frames are accepted again.
- New option `high_frequency_loop` (default `false`): run the main loop without its pause, so the `E5` goes out
  up to about 16 ms sooner.
- CI: actions pinned to commit SHAs.

## 0.3.0 (2026-12-13)

- `online` now also goes off during an IEC readout (after `online_timeout`, the meter sends no M-Bus frames
  then). Before it stayed on with the last state for the whole readout.
- On libamis v0.6.1 (default `libamis_source`): an echo of the repeated acknowledgement no longer shows up as a
  data line `050` with `repeat_fast_ack` at 9600 baud. 0.6.0 still builds.
- Two or more meters on one ESP (one `amis:` entry per meter): the log tag is then `amis.<id>`, a different
  `libamis_source` per entry gives a clear error instead of a Python traceback, new README section
  "Two meters on one ESP" and a build test with two instances in CI.

## 0.2.0 (2026-12-12)

- IEC readout: `max_baud_rate: 9600` (a real TD-3511 accepts it although it reports 19200) and
  `baud_fallback` (try 19200 → 9600 → 300 baud if the head cannot receive the fast rate). The log tells the
  rate that delivered the data; `iec_data_baud()` and `iec_fallbacks()` for lambdas.
- New `inventory_number` text sensor: register 0.0.0 of the billing data set, the grid operator's inventory number
  (“INV.NR.” on the meter, whose legend calls 0.0.0 “Serialnummer”). The `serial_number` sensor stays the
  identification, which is the manufacturer number (G23-511-… on the rating plate); its documentation says so now.
- On libamis v0.6.0 (default `libamis_source`). An older libamis (e.g. an old `libamis_source`) now stops the build
  with a clear error instead of unknown functions.

## 0.1.0 (2026-12-07)

- First version: `amis` component on libamis v0.5.0 (M-Bus values, meter clock, status, online), IEC 62056-21
  readout as the actions `amis.read_identification`, `amis.read_billing_data` and `amis.abort_iec` with
  `on_iec_line` / `on_iec_finished` and `billing` sensors.
- Exact energy counters, because ESPHome sensors are 32-bit floats: `*_since_boot` sensors (small numbers,
  `total_increasing`) and `*_exact` text sensors (the full reading as decimal text, for a template sensor in Home
  Assistant). The normal counter sensors are unchanged.
- The counters as exact integers for lambdas: `has_reading()`, `import_active_energy_wh()`,
  `export_active_energy_wh()`, `import_reactive_energy_varh()`, `export_reactive_energy_varh()`.
- Quarter-hour demand computed from 1.8.0 / 2.8.0 at the quarter-hour boundaries of the meter clock: maximum
  of the current and the previous month with time stamps, and the running quarter hour; the maxima are kept in
  flash.
- After a billing readout the maxima 1.6.0 / 2.6.0 of the current and the previous month from the meter are
  taken over where they are higher than the computed ones (or none is known yet).
- `serial_number` is the identification of the meter (also after a billing readout), not register 0.0.0, which
  holds a different device address at the tested TD-3511 (libamis 0.5.0 `serial_number()`; 0.0.0 is logged from
  `device_address()`).
- Billing values of past periods (`history: n`, e.g. 1.6.0 of the previous month) and their time stamps
  (`billing_timestamp` text sensors, ISO 8601 with CET/CEST offset).
- Examples for the Seeed XIAO ESP32-C6 (ESP-IDF) and the ESP8266 reading head (ESP-12E); they publish
  every value once per second (no throttle filters, a comment shows how to thin out values for the recorder)
  and keep energy in Wh (a conversion to kWh would round the float a second time).
- Bench configurations and a meter simulator (`tests/meter_sim.py`: encrypted M-Bus frames with a test key,
  fault cases, IEC 62056-21 readout) for tests with a USB serial adapter.
