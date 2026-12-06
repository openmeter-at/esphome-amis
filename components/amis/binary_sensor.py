import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_CONNECTIVITY, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_AMIS_ID, AmisComponent

DEPENDENCIES = ["amis"]

CONF_ONLINE = "online"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_AMIS_ID): cv.use_id(AmisComponent),
        # true while valid readings arrive (the last one is younger than online_timeout)
        cv.Optional(CONF_ONLINE): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_CONNECTIVITY, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_AMIS_ID])
    if conf := config.get(CONF_ONLINE):
        sens = await binary_sensor.new_binary_sensor(conf)
        cg.add(hub.set_online_binary_sensor(sens))
