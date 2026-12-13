# esphome-amis

ESPHome external component for the **Siemens AMIS smart meter** (TD-3511 / TD-3512) of **Netz Oberösterreich**
(Upper Austria), read through the optical customer interface with an IR reading head. Built on
[libamis](https://github.com/openmeter-at/libamis) (MIT), which does the protocol work: M-Bus frame detection,
the `E5` acknowledgements the meter needs, AES-128 decryption with your key and decoding of the values.

- All values the meter sends every second: 1.8.0, 2.8.0, 3.8.1, 4.8.1, 1.7.0, 2.7.0, 3.7.0, 4.7.0, 1.128.0, the
  meter clock, plus the power balance
- Sensors with `device_class` / `state_class` for the Home Assistant **energy dashboard**
- Status text sensor and `online` binary sensor
- Optional: **IEC 62056-21 readout** (serial number, billing data set) as ESPHome actions, to be started from a
  button, `on_boot`, a script or Home Assistant
- ESP32 (ESP-IDF or Arduino, e.g. ESP32-C6, S2, S3, C3) and ESP8266

**Status:** 0.3.0. Built for ESP8266, ESP32-C6 and ESP32-S2 with ESPHome 2026.11; tested on an ESP8266 and an
ESP32-S2 against a simulated meter (M-Bus values, fault cases, serial number and billing data set), and running
at a real TD-3511 on an ESP8266 reading head (M-Bus values, serial number, billing data set at 9600 baud, also
after falling back from 19200) and on a Seeed XIAO ESP32-C6 reading head (M-Bus values, serial number, billing
data set at 19200 baud).

## Hardware

Any IR reading head for the AMIS works if its LED and phototransistor are on a UART: TX drives the IR LED, RX
gets the phototransistor. Polarity as usual for these heads (TX low = LED on, light = RX low), i.e. no
`inverted` pins needed.

The `E5` acknowledgement has to reach the meter within about 85 ms after each frame. The component answers from
its `loop()`, so keep the main loop free of long blocking work (on the ESP8266 the network stack is normally
fine; tested latency 50–66 ms). `high_frequency_loop: true` saves the pause of up to about 16 ms between two
loop runs, at the cost of CPU time and power; it does not help against a component that blocks the loop.

## Configuration

```yaml
external_components:
  - source: github://openmeter-at/esphome-amis@v0.3.0
    components: [amis]

uart:
  id: meter_uart
  tx_pin: GPIO16
  rx_pin: GPIO17
  baud_rate: 9600
  data_bits: 8
  parity: EVEN
  stop_bits: 1

amis:
  id: meter
  uart_id: meter_uart
  key: !secret amis_key      # 32 hex digits from the Netz OÖ customer portal

sensor:
  - platform: amis
    import_active_energy:
      name: "Energy import"
    import_active_power:
      name: "Power import"
    # ... see below
```

Complete examples: [Seeed XIAO ESP32-C6](examples/amis-xiao-esp32c6.yaml) (ESP-IDF, log on USB) and the
[ESP8266 reading head](examples/amis-esp12e.yaml) of the
[amis_smartmeter_reader](https://github.com/openmeter-at/amis_smartmeter_reader) firmware (ESP-12E, head on
UART0, so `logger: baud_rate: 0`).

### `amis:`

| Option | Default | |
|---|---|---|
| `uart_id` | | the UART of the reading head, 9600 8E1 (checked) |
| `key` | required | AES key from the Netz OÖ customer portal, 32 hex digits; spaces, `:` and `-` allowed |
| `online_timeout` | `5s` | `online` goes off when no valid reading came for this long |
| `replay_check` | `true` | accept a reading only if the meter time moved forward (protection against replayed frames, see libamis) |
| `high_frequency_loop` | `false` | run the main loop without pause, so the `E5` goes out up to about 16 ms sooner (more CPU time and power) |
| `iec` | | options of the IEC readout: `max_baud_rate` (`300`, `9600` or `19200`, default `300`), `repeat_fast_ack` (default `false`, experimental), `baud_fallback` (default `false`: try the next lower rate if the head cannot receive the fast one, needs libamis 0.6), `total_timeout` (default `120s`) |
| `on_iec_line` | | automation for every data line of an IEC readout, see below |
| `on_iec_finished` | | automation at the end of an IEC readout, see below |
| `libamis_source` | `https://github.com/openmeter-at/libamis.git#v0.6.1` | where to get libamis (any PlatformIO library spec, e.g. `symlink:///path/to/libamis` for development); at least 0.6.0, an older one stops the build with a clear error |

With a key, libamis only accepts encrypted frames with the header and record layout of the AMIS, and only
complete frames (all 10 values). The component sets `-DLIBAMIS_MAX_FRAME=128` for the whole build (the AMIS sends
101-byte frames).

### Sensors (`platform: amis`)

The keys follow the names ESPHome uses for energy meters (`import_active_energy` etc., as in `sdm_meter`): the
direction first, import = drawn from the grid, export = fed into the grid.

| Key | OBIS | Unit | device_class / state_class |
|---|---|---|---|
| `import_active_energy` | 1.8.0 | Wh | energy / total_increasing |
| `export_active_energy` | 2.8.0 | Wh | energy / total_increasing |
| `import_reactive_energy` | 3.8.1 | varh | reactive_energy / total_increasing |
| `export_reactive_energy` | 4.8.1 | varh | reactive_energy / total_increasing |
| `import_active_power` | 1.7.0 | W | power / measurement |
| `export_active_power` | 2.7.0 | W | power / measurement |
| `import_reactive_power` | 3.7.0 | var | reactive_power / measurement |
| `export_reactive_power` | 4.7.0 | var | reactive_power / measurement |
| `active_power` | 1.7.0 − 2.7.0 | W | power / measurement (positive = drawing from the grid) |
| `inkasso` | 1.128.0 | Wh | measurement (prepayment register, signed) |
| `import_active_energy_since_boot` / `export_active_energy_since_boot` | 1.8.0 / 2.8.0 | Wh | energy / total_increasing, counted from the first reading after boot (see below) |
| `import_reactive_energy_since_boot` / `export_reactive_energy_since_boot` | 3.8.1 / 4.8.1 | varh | reactive_energy / total_increasing, likewise |
| `import_max_demand` / `export_max_demand` | from 1.8.0 / 2.8.0 | W | power / measurement, highest quarter-hour demand of the current month (see below) |
| `import_max_demand_previous_month` / `export_max_demand_previous_month` | | W | power / measurement, the same for the previous month |
| `import_quarter_hour_demand` / `export_quarter_hour_demand` | | W | power / measurement, the running quarter hour |
| `billing` | any | | list of values from the IEC billing data set, see below |

The meter sends a frame every second and every value is published each time, so the examples show the current
values. Home Assistant stores a new state whenever a value changes; if that is too much for your recorder, thin
out what you only need for graphs with ESPHome filters, e.g. `throttle_average: 10s` for power and `throttle: 60s`
for energy, or exclude the entities from the recorder. Keep energy in Wh: the energy dashboard converts it
itself, while `multiply: 0.001` to kWh rounds the 32-bit float a second time (with a reading of 52,345,678 Wh the
kWh sensor shows 52,345.684 kWh, 6 Wh off; in Wh it is at most half a step, 2 Wh at that size).

For zero export control (feeding in no more than you use) keep `active_power` unfiltered: the meter sends its power
values once per second in whole watts, so the value is on average about 0.5 s old when it is published, plus the
time to Home Assistant and the inverter. Faster is not possible with this meter. Control loops on the ESP itself
(`on_value`) avoid the way through Home Assistant.

### Exact energy counters

ESPHome sensors are 32-bit floats, on the device and in the API to Home Assistant. Above 16,777,216 Wh
(16,777 kWh) a counter is no longer exact to the Wh: steps of 2 Wh up to 33,554 kWh, 4 Wh up to 67,108 kWh,
8 Wh up to 134,217 kWh (`multiply: 0.001` to kWh does not help, it even adds a second rounding). libamis
itself delivers the exact `uint32_t`. The error does not add up and the value never goes backwards, so for the
energy dashboard it is at most one step per hour value. The normal sensors stay as they are (`total_increasing`,
ready for the energy dashboard); for an exact value pick one of two additions:

- **`*_since_boot` sensors** count from the first reading after boot. The numbers stay small and therefore exact
  (up to 16,777 kWh since the last restart), and Home Assistant (`total_increasing`) takes the drop to 0 after a
  restart as a meter reset and counts on. But the energy between the last value before a restart (OTA update,
  power failure, crash) and the first one after it is lost for the statistics, so over time they drift below
  the meter. Use them for small exact numbers (template sensors, daily values), not for the energy dashboard.
  For the energy dashboard the normal sensors are the better choice (no loss at restarts, error at most one step);
  if it must be exact to the Wh, use the template below.
- **`*_exact` text sensors** (`import_active_energy_exact`, `export_active_energy_exact`, `import_reactive_energy_exact`,
  `export_reactive_energy_exact`) carry the full meter reading as decimal text in Wh/varh, e.g. `22345709`, and
  are only published when the value changes. Home Assistant computes with double precision, so a template sensor
  turns them into an exact energy sensor:

  ```yaml
  # Home Assistant configuration.yaml
  template:
    - sensor:
        - name: "Energy import exact"
          unit_of_measurement: kWh
          device_class: energy
          state_class: total_increasing
          state: "{{ states('sensor.amis_reader_energy_import_exact') | int / 1000 }}"
          availability: "{{ states('sensor.amis_reader_energy_import_exact') | is_number }}"
  recorder:
    exclude:
      entity_globs:
        - sensor.amis_reader_*_exact   # text states, every change would land in the history
  ```

On the bench a reading of 22,345,709 Wh came out as 22345708 in the normal sensor, 22345709 in the text sensor.
Cost of all eight (four of each) on an ESP8266: about 400 bytes RAM and 1 KB flash.

For lambdas the component also offers the counters as exact integers, whether or not any sensor is configured for
them. They hold the value of the last valid frame (also while the meter sends nothing, see the `online` binary
sensor) and are 0 until `has_reading()` is true:

| Method | Counter | Unit |
|---|---|---|
| `id(meter).has_reading()` | at least one frame received since boot | |
| `id(meter).import_active_energy_wh()` | 1.8.0 | Wh (`uint32_t`) |
| `id(meter).export_active_energy_wh()` | 2.8.0 | Wh |
| `id(meter).import_reactive_energy_varh()` | 3.8.1 | varh |
| `id(meter).export_reactive_energy_varh()` | 4.8.1 | varh |

For example the exact reading over MQTT once a minute, or your own text sensor:

```yaml
interval:
  - interval: 60s
    then:
      - if:
          condition:
            lambda: 'return id(meter).has_reading();'
          then:
            - mqtt.publish:
                topic: amis-reader/import_wh
                payload: !lambda 'return to_string(id(meter).import_active_energy_wh());'

text_sensor:
  - platform: template
    name: "Energy import kWh"
    update_interval: 60s
    lambda: |-
      if (!id(meter).has_reading()) return {};
      const uint32_t wh = id(meter).import_active_energy_wh();
      char buf[16];
      snprintf(buf, sizeof(buf), "%u.%03u", (unsigned) (wh / 1000), (unsigned) (wh % 1000));
      return std::string(buf);
```

### Quarter-hour demand

The demand-dependent part of the grid fee is based on the highest average power of a quarter hour in a month
(1.6.0). The meter only reports it in the billing data set (IEC readout, see below), so the component also computes
it from the counters, without any readout:

- At every full quarter hour **of the meter clock** (from the M-Bus frame, so no NTP is needed and the boundaries
  are those of the meter) the component takes 1.8.0 (and 2.8.0). The energy of a quarter hour times 4 is its
  average power, e.g. 750 Wh → 3000 W.
- `import_max_demand` is the highest value of the current month, `import_max_demand_previous_month` the one of
  the previous month; the text sensors `import_max_demand_time` / `import_max_demand_previous_month_time` say
  when that quarter hour started (ISO 8601, device_class timestamp). Export likewise with 2.8.0.
- `import_quarter_hour_demand` is the running quarter hour so far: the energy since the boundary times 4. It
  rises during the quarter hour and ends at its demand, so you can see how close you get to the month's maximum.
- At the first quarter hour of a new month the maximum becomes the previous month and the new month starts at
  0 W. If a whole month passed without data, the previous month is unknown.
- The maxima are saved in flash (only when they change, at most a few times a month) and survive restarts and
  power cuts. The ESP8266 needs no `restore_from_flash` for it.

It is computed, not read from the meter: a quarter hour only counts if readings came within 10 s after both of
its boundaries (each second normally). After a restart, an IEC readout or a gap in the data, that quarter hour is
skipped, so the computed maximum can be lower than the one Netz OÖ bills, never higher by more than the counter
resolution (1 Wh → 4 W).

After a successful `amis.read_billing_data` the component takes over the maxima the meter reports (1.6.0 / 2.6.0
of the current and the previous month) where they are higher than the computed ones or none is known yet, e.g.
after the first start. They are saved like the computed ones; the time is then the meter's time stamp. To see the
billed values themselves, use `billing` sensors with `obis: "1.6.0"` and `history: 0` / `1` (see below).

```yaml
sensor:
  - platform: amis
    import_max_demand:
      name: "Max demand import"
    import_max_demand_previous_month:
      name: "Max demand import previous month"
    import_quarter_hour_demand:
      name: "Quarter hour demand import"
text_sensor:
  - platform: amis
    import_max_demand_time:
      name: "Max demand import time"
    import_max_demand_previous_month_time:
      name: "Max demand import previous month time"
```

### Two meters on one ESP

Some reading heads have a second optical head on a cable, for example for a heat pump meter next to the main
meter. Give each meter its own UART and its own `amis:` entry (with its own key), and pick the meter with
`amis_id` in the sensors and actions:

```yaml
uart:
  - id: uart_main
    tx_pin: GPIO16
    rx_pin: GPIO17
    baud_rate: 9600
    parity: EVEN
  - id: uart_heat_pump
    tx_pin: GPIO0
    rx_pin: GPIO1
    baud_rate: 9600
    parity: EVEN

amis:
  - id: meter_main
    uart_id: uart_main
    key: !secret amis_key_main
  - id: meter_heat_pump
    uart_id: uart_heat_pump
    key: !secret amis_key_heat_pump

sensor:
  - platform: amis
    amis_id: meter_main
    active_power:
      name: "Power balance"
  - platform: amis
    amis_id: meter_heat_pump
    import_active_power:
      name: "Heat pump power"
```

- With more than one meter the log tag is `amis.<id>` instead of `amis`, so the log tells them apart.
- All `amis:` entries use the same libamis; a different `libamis_source` per entry is refused.
- The quarter-hour maxima are saved per meter (the key is derived from the `id`): renaming an `id` starts
  them over.
- ESP32: every UART controller can use any pins. ESP8266: only UART0 has a hardware receiver, the second head
  runs on a software UART (any two free GPIOs). That builds, but has not been tried at a meter yet.

## IEC 62056-21 readout (optional)

> **Note:** The Netz OÖ specification of the customer interface only describes the M-Bus protocol and limits the
> answers of the reading head to `E5` (section 2.3.10). It does not cover an IEC 62056-21 readout; Netz OÖ uses
> the optical port as its service interface as well (section 4). Use it at your own responsibility.
> **While a readout runs and up to about 1 minute afterwards the meter sends no M-Bus values** (it has to find
> the reading head again). Nothing is sent to the meter unless you call one of the actions below.

The readout runs only in mode C, reads data and never programs anything. The component switches the UART to
300 baud 7E1 for it and back to 9600 8E1 afterwards.

| Action | |
|---|---|
| `amis.read_identification: meter` | identification only: serial number, takes about 10–15 s at a real meter |
| `amis.read_billing_data: meter` | complete billing data set (identification, tariff registers 1.8.1–1.8.6, maximum demand 1.6.0/2.6.0, voltages, currents, historic values …); about 7 min at 300 baud |
| `amis.abort_iec: meter` | stop a running readout at once and return to M-Bus |

They are ordinary ESPHome actions, so start them from wherever fits:

```yaml
button:
  - platform: template
    name: "Read billing data set"
    entity_category: config
    on_press:
      - amis.read_billing_data: meter

esphome:
  on_boot:
    priority: -100
    then:
      - delay: 30s
      - amis.read_identification: meter   # serial number once after every start
```

or with `time:` / `on_time` once a day, or from a Home Assistant automation through a button entity.

Results:

- The meter has two numbers (checked against the front plate of a TD-3511):
  - `serial_number` text sensor: the **manufacturer number**, the identification the meter sends at the start of
    every readout (also `amis.read_identification`), e.g. `3511C01200123456` for G23-511-C.01/200-123456 on the
    rating plate. The original AMIS reader shows this number as its serial number.
  - `inventory_number` text sensor: register 0.0.0 of the billing data set, the **inventory number** of the grid
    operator, e.g. `000123456` for the sticker “INV.NR.: 000.123.456”. The legend on the meter calls 0.0.0
    “Serialnummer”. Only after `amis.read_billing_data`.
- `billing` sensors and `billing_timestamp` text sensors, published when the readout completed successfully:

  ```yaml
  sensor:
    - platform: amis
      billing:
        - obis: "1.6.0"            # maximum quarter-hour demand import, current month
          name: "Maximum demand import"
          unit_of_measurement: kW
          device_class: power
        - obis: "1.6.0"
          history: 1               # previous month
          name: "Maximum demand import previous month"
          unit_of_measurement: kW
          device_class: power
        - obis: "32.7"
          name: "Voltage L1"
          unit_of_measurement: V

  text_sensor:
    - platform: amis
      billing_timestamp:           # when the maximum occurred (second bracket), device_class timestamp
        - obis: "1.6.0"
          name: "Maximum demand import time"
        - obis: "1.6.0"
          history: 1
          name: "Maximum demand import previous month time"
  ```

  The meter sends the current value with the plain code and the values of past billing periods (months) with
  `*` and the reset counter 0.1.0, newest first (`&` instead of `*` after a manual reset):

  ```
  1.6.0(2.976*kW)(26-12-04 16:15)     history: 0 (default), current month
  1.6.0*73(4.632)(26-11-28 17:45)     history: 1, previous month
  1.6.0*72(4.463)(26-10-10 19:00)     history: 2 ...
  ```

  `obis` is compared with the code at the start of the line, `history: n` takes the n-th historic value after it,
  so it keeps working when the reset counter moves on. The value is the number in the first bracket (in the unit
  the meter uses, kW here; `multiply: 1000` with `unit_of_measurement: W` gives watts). The time stamp is the
  meter's local time; the component adds the CET/CEST offset by the Austrian DST rules. Unused historic entries
  carry the value 0 and the date 05-01-01 00:00.
  A float has about 7 significant digits, so energy registers like 1.8.1 (kWh with three decimals) lose the Wh
  digits above 16,384 kWh; use `on_iec_line` (text) if you need them exact.
- `on_iec_line` with the variables `obis`, `value`, `unit` and `extra` (second bracket, e.g. a time stamp), all
  `std::string`. The lines are provisional until `on_iec_finished` reports success: the TD-351x sends the data set
  without a block check.
- `on_iec_finished` with `success` (`bool`), `serial` and `error` (`std::string`).

```yaml
amis:
  id: meter
  # ...
  on_iec_line:
    - logger.log:
        format: "%s = %s %s"
        args: [obis.c_str(), value.c_str(), unit.c_str()]
  on_iec_finished:
    - if:
        condition:
          lambda: return !success;
        then:
          - logger.log:
              format: "IEC readout failed: %s"
              args: [error.c_str()]
```

All raw lines appear in the log at DEBUG level. Before each baud rate change the component waits until its last
bytes are on the line (up to about 200 ms at 300 baud), so ESPHome logs "amis took a long time for an operation"
once or twice per readout; that is expected. A faster data rate needs `repeat_fast_ack: true` at a real TD-351x
(it refuses the first acknowledgement). At a real TD-3511 the billing data set took 26 s at 19200 baud (head
`amis_xiao_c6`) and 33 s at 9600 baud (ESP8266 AMIS head, which cannot receive 19200 from the meter), instead of
about 7 minutes at 300 baud. With `baud_fallback: true` the readout tries 19200, then 9600, then 300 baud, so
one setting works with both heads:

```yaml
amis:
  iec:
    max_baud_rate: 19200
    repeat_fast_ack: true
    baud_fallback: true
```

The log shows the rate that delivered the data ("Data rate 9600 Bd"); `id(meter).iec_data_baud()` returns it in
a lambda. 300 baud stays the default (see the libamis documentation).

## Limitations

- UART parity and framing errors are not reported to libamis (ESPHome's UART API does not expose them). M-Bus
  relies on parity plus the 8-bit checksum; with a key the AES layout check of libamis rejects corrupted frames.
- One reading head per UART; several meters need several UARTs (see [Two meters on one ESP](#two-meters-on-one-esp)).
- As M-Bus slave the reading head may only answer with `E5`, and the interface only works with the terminal
  cover closed (Netz OÖ).

## Development

`tests/host` has PC tests of the quarter-hour demand logic (`make -C tests/host`, `make -C tests/host sanitize`).
`tests/` holds bench configurations that use the component from this checkout (`type: local`):

```bash
esphome compile tests/build-xiao-esp32c6.yaml
esphome compile tests/bench-esp8266.yaml     # ESP8266, head UART0 on the USB adapter
esphome compile tests/build-two-meters-esp8266.yaml  # two amis instances
esphome compile tests/bench-esp32s2.yaml     # Wemos S2 mini, UART on GPIO17/18
```

The bench configurations open an access point (`amis-bench`, `amis-bench-s2`) and serve the entities on
`http://192.168.4.1/`, so a PC can play the meter on the serial port and read the results over HTTP.
`tests/meter_sim.py` is that meter: it sends encrypted M-Bus frames with the test key
`00112233445566778899AABBCCDDEEFF` (set it as `key:`), checks the E5 answers, plays fault cases and can answer an
IEC 62056-21 readout:

```bash
uv run --with pyserial --with cryptography tests/meter_sim.py --port /dev/ttyUSB0 --frames 30 --hold 600
uv run --with pyserial --with cryptography tests/meter_sim.py --port /dev/ttyUSB0 --iec ident --frames 10
```

The component is written from the libamis API and the ESPHome documentation only; no code was taken from other
AMIS projects.

## License

MIT, see [LICENSE](LICENSE). Not affiliated with Netz Oberösterreich or Siemens.
