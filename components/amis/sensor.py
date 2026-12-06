import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_REACTIVE_ENERGY,
    DEVICE_CLASS_REACTIVE_POWER,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_VOLT_AMPS_REACTIVE,
    UNIT_VOLT_AMPS_REACTIVE_HOURS,
    UNIT_WATT,
    UNIT_WATT_HOURS,
)

from . import CONF_AMIS_ID, AmisComponent, amis_ns

Counter = amis_ns.enum("Counter")
DemandDirection = amis_ns.enum("DemandDirection")
DemandValue = amis_ns.enum("DemandValue")

DEPENDENCIES = ["amis"]

CONF_OBIS = "obis"
CONF_BILLING = "billing"
CONF_HISTORY = "history"


def _energy(device_class, unit, icon=cv.UNDEFINED):
    return sensor.sensor_schema(
        unit_of_measurement=unit,
        accuracy_decimals=0,
        device_class=device_class,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        icon=icon,
    )


def _power(device_class, unit):
    return sensor.sensor_schema(
        unit_of_measurement=unit,
        accuracy_decimals=0,
        device_class=device_class,
        state_class=STATE_CLASS_MEASUREMENT,
    )


# key -> (schema, C++ setter). Units are those the meter sends (Wh, varh, W, var); use a multiply filter for kWh.
SENSORS = {
    "import_active_energy": (_energy(DEVICE_CLASS_ENERGY, UNIT_WATT_HOURS), "set_import_active_energy_sensor"),  # 1.8.0
    "export_active_energy": (_energy(DEVICE_CLASS_ENERGY, UNIT_WATT_HOURS), "set_export_active_energy_sensor"),  # 2.8.0
    "import_reactive_energy": (  # 3.8.1
        _energy(DEVICE_CLASS_REACTIVE_ENERGY, UNIT_VOLT_AMPS_REACTIVE_HOURS),
        "set_import_reactive_energy_sensor",
    ),
    "export_reactive_energy": (  # 4.8.1
        _energy(DEVICE_CLASS_REACTIVE_ENERGY, UNIT_VOLT_AMPS_REACTIVE_HOURS),
        "set_export_reactive_energy_sensor",
    ),
    "import_active_power": (_power(DEVICE_CLASS_POWER, UNIT_WATT), "set_import_active_power_sensor"),  # 1.7.0
    "export_active_power": (_power(DEVICE_CLASS_POWER, UNIT_WATT), "set_export_active_power_sensor"),  # 2.7.0
    "import_reactive_power": (  # 3.7.0
        _power(DEVICE_CLASS_REACTIVE_POWER, UNIT_VOLT_AMPS_REACTIVE),
        "set_import_reactive_power_sensor",
    ),
    "export_reactive_power": (  # 4.7.0
        _power(DEVICE_CLASS_REACTIVE_POWER, UNIT_VOLT_AMPS_REACTIVE),
        "set_export_reactive_power_sensor",
    ),
    # 1.7.0 - 2.7.0, positive = drawing from the grid
    "active_power": (_power(DEVICE_CLASS_POWER, UNIT_WATT), "set_active_power_sensor"),
    # 1.128.0 prepayment ("Inkasso") register, signed, not a meter reading for the energy dashboard
    "inkasso": (
        sensor.sensor_schema(
            unit_of_measurement=UNIT_WATT_HOURS,
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
            icon="mdi:cash-register",
        ),
        "set_inkasso_sensor",
    ),
}

# Energy counted since the first reading after boot (exact as a float up to 16,777,216 Wh since boot);
# key -> counter index
SINCE_BOOT_SENSORS = {
    "import_active_energy_since_boot": ("COUNTER_ENERGY_IMPORT", DEVICE_CLASS_ENERGY, UNIT_WATT_HOURS),
    "export_active_energy_since_boot": ("COUNTER_ENERGY_EXPORT", DEVICE_CLASS_ENERGY, UNIT_WATT_HOURS),
    "import_reactive_energy_since_boot": (
        "COUNTER_REACTIVE_ENERGY_IMPORT",
        DEVICE_CLASS_REACTIVE_ENERGY,
        UNIT_VOLT_AMPS_REACTIVE_HOURS,
    ),
    "export_reactive_energy_since_boot": (
        "COUNTER_REACTIVE_ENERGY_EXPORT",
        DEVICE_CLASS_REACTIVE_ENERGY,
        UNIT_VOLT_AMPS_REACTIVE_HOURS,
    ),
}

# Quarter-hour demand computed from 1.8.0 / 2.8.0 at the quarter-hour boundaries of the meter clock (average power of
# each quarter hour, the base of the demand-dependent grid fee). key -> (direction, value)
DEMAND_SENSORS = {
    "import_max_demand": ("DEMAND_IMPORT", "DEMAND_MAX_CURRENT_MONTH"),
    "import_max_demand_previous_month": ("DEMAND_IMPORT", "DEMAND_MAX_PREVIOUS_MONTH"),
    "import_quarter_hour_demand": ("DEMAND_IMPORT", "DEMAND_RUNNING"),
    "export_max_demand": ("DEMAND_EXPORT", "DEMAND_MAX_CURRENT_MONTH"),
    "export_max_demand_previous_month": ("DEMAND_EXPORT", "DEMAND_MAX_PREVIOUS_MONTH"),
    "export_quarter_hour_demand": ("DEMAND_EXPORT", "DEMAND_RUNNING"),
}

# A value from the IEC 62056-21 billing data set, published when a readout (amis.read_billing_data) completes
# history 0 = current value, 1 = previous billing period ("1.6.0*73"), 2 = the one before ...
BILLING_SCHEMA = sensor.sensor_schema(accuracy_decimals=3).extend(
    {
        cv.Required(CONF_OBIS): cv.All(cv.string_strict, cv.Length(min=1, max=19)),
        cv.Optional(CONF_HISTORY, default=0): cv.int_range(min=0, max=99),
    }
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_AMIS_ID): cv.use_id(AmisComponent),
        **{cv.Optional(key): schema for key, (schema, _) in SENSORS.items()},
        **{
            cv.Optional(key): _energy(device_class, unit)
            for key, (_, device_class, unit) in SINCE_BOOT_SENSORS.items()
        },
        **{
            cv.Optional(key): _power(DEVICE_CLASS_POWER, UNIT_WATT)
            for key in DEMAND_SENSORS
        },
        cv.Optional(CONF_BILLING): cv.ensure_list(BILLING_SCHEMA),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_AMIS_ID])
    for key, (_, setter) in SENSORS.items():
        if conf := config.get(key):
            sens = await sensor.new_sensor(conf)
            cg.add(getattr(hub, setter)(sens))
    for key, (counter, _, _) in SINCE_BOOT_SENSORS.items():
        if conf := config.get(key):
            sens = await sensor.new_sensor(conf)
            cg.add(hub.set_since_boot_sensor(getattr(Counter, counter), sens))
    for key, (direction, value) in DEMAND_SENSORS.items():
        if conf := config.get(key):
            sens = await sensor.new_sensor(conf)
            cg.add(
                hub.set_demand_sensor(getattr(DemandDirection, direction), getattr(DemandValue, value), sens)
            )
    for conf in config.get(CONF_BILLING, []):
        sens = await sensor.new_sensor(conf)
        cg.add(hub.add_billing_sensor(conf[CONF_OBIS], conf[CONF_HISTORY], sens))
