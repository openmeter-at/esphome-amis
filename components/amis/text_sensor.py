import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_TIMESTAMP, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_AMIS_ID, AmisComponent, amis_ns

DemandDirection = amis_ns.enum("DemandDirection")
DemandValue = amis_ns.enum("DemandValue")
Counter = amis_ns.enum("Counter")

# The energy counters as exact decimal text in Wh/varh (a sensor is a 32-bit float and loses the last digits above
# 16,777,216 Wh). Published only when the value changes. key -> counter index
EXACT_TEXT_SENSORS = {
    "import_active_energy_exact": "COUNTER_ENERGY_IMPORT",  # 1.8.0 in Wh
    "export_active_energy_exact": "COUNTER_ENERGY_EXPORT",  # 2.8.0 in Wh
    "import_reactive_energy_exact": "COUNTER_REACTIVE_ENERGY_IMPORT",  # 3.8.1 in varh
    "export_reactive_energy_exact": "COUNTER_REACTIVE_ENERGY_EXPORT",  # 4.8.1 in varh
}

# When the quarter-hour demand maxima occurred (start of the quarter hour), ISO 8601 with CET/CEST offset
DEMAND_TIME_SENSORS = {
    "import_max_demand_time": ("DEMAND_IMPORT", "DEMAND_MAX_CURRENT_MONTH"),
    "import_max_demand_previous_month_time": ("DEMAND_IMPORT", "DEMAND_MAX_PREVIOUS_MONTH"),
    "export_max_demand_time": ("DEMAND_EXPORT", "DEMAND_MAX_CURRENT_MONTH"),
    "export_max_demand_previous_month_time": ("DEMAND_EXPORT", "DEMAND_MAX_PREVIOUS_MONTH"),
}

DEPENDENCIES = ["amis"]

TEXT_SENSORS = {
    # meter clock as ISO 8601 with UTC offset (CET/CEST), e.g. 2026-12-05T14:03:17+01:00
    "meter_time": (
        text_sensor.text_sensor_schema(device_class=DEVICE_CLASS_TIMESTAMP, icon="mdi:clock-outline"),
        "set_meter_time_text_sensor",
    ),
    # "ok", "waiting for meter", the last libamis error, or the state of an IEC readout
    "status": (
        text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:information-outline"),
        "set_status_text_sensor",
    ),
    # manufacturer number of the meter: the identification from every IEC 62056-21 readout (amis.read_identification /
    # amis.read_billing_data), e.g. 3511C01200123456 = G23-511-C.01/200-123456 on the rating plate (also OBIS 0.0.1)
    "serial_number": (
        text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:numeric"),
        "set_serial_number_text_sensor",
    ),
    # inventory number of the grid operator: register 0.0.0 of the billing data set (amis.read_billing_data only),
    # e.g. 000123456 = "INV.NR.: 000.123.456" on the meter, whose legend calls 0.0.0 "Serialnummer"
    "inventory_number": (
        text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:numeric"),
        "set_inventory_number_text_sensor",
    ),
}

CONF_BILLING_TIMESTAMP = "billing_timestamp"

# Time stamp of a value from the IEC billing data set (e.g. when the maximum demand 1.6.0 occurred), published when a
# readout (amis.read_billing_data) completes. obis and history as for the billing sensors.
BILLING_TIMESTAMP_SCHEMA = text_sensor.text_sensor_schema(
    device_class=DEVICE_CLASS_TIMESTAMP, icon="mdi:clock-outline"
).extend(
    {
        cv.Required("obis"): cv.All(cv.string_strict, cv.Length(min=1, max=19)),
        cv.Optional("history", default=0): cv.int_range(min=0, max=99),
    }
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_AMIS_ID): cv.use_id(AmisComponent),
        **{cv.Optional(key): schema for key, (schema, _) in TEXT_SENSORS.items()},
        **{
            cv.Optional(key): text_sensor.text_sensor_schema(
                device_class=DEVICE_CLASS_TIMESTAMP, icon="mdi:clock-outline"
            )
            for key in DEMAND_TIME_SENSORS
        },
        **{cv.Optional(key): text_sensor.text_sensor_schema(icon="mdi:counter") for key in EXACT_TEXT_SENSORS},
        cv.Optional(CONF_BILLING_TIMESTAMP): cv.ensure_list(BILLING_TIMESTAMP_SCHEMA),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_AMIS_ID])
    for key, (_, setter) in TEXT_SENSORS.items():
        if conf := config.get(key):
            sens = await text_sensor.new_text_sensor(conf)
            cg.add(getattr(hub, setter)(sens))
    for key, (direction, value) in DEMAND_TIME_SENSORS.items():
        if conf := config.get(key):
            sens = await text_sensor.new_text_sensor(conf)
            cg.add(
                hub.set_demand_time_text_sensor(
                    getattr(DemandDirection, direction), getattr(DemandValue, value), sens
                )
            )
    for key, counter in EXACT_TEXT_SENSORS.items():
        if conf := config.get(key):
            sens = await text_sensor.new_text_sensor(conf)
            cg.add(hub.set_exact_text_sensor(getattr(Counter, counter), sens))
    for conf in config.get(CONF_BILLING_TIMESTAMP, []):
        sens = await text_sensor.new_text_sensor(conf)
        cg.add(hub.add_billing_timestamp_text_sensor(conf["obis"], conf["history"], sens))
