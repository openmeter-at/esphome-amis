# Changelog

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
