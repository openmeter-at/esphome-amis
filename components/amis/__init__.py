"""ESPHome component for the Siemens AMIS smart meter (TD-3511/TD-3512, Netz Oberoesterreich), based on libamis."""

import inspect
import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TRIGGER_ID
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.helpers import fnv1_hash

CODEOWNERS = ["@rossiniscarface"]
DEPENDENCIES = ["uart"]
MULTI_CONF = True

CONF_AMIS_ID = "amis_id"
CONF_KEY = "key"
CONF_ONLINE_TIMEOUT = "online_timeout"
CONF_REPLAY_CHECK = "replay_check"
CONF_HIGH_FREQUENCY_LOOP = "high_frequency_loop"
CONF_LIBAMIS_SOURCE = "libamis_source"
CONF_IEC = "iec"
CONF_MAX_BAUD_RATE = "max_baud_rate"
CONF_REPEAT_FAST_ACK = "repeat_fast_ack"
CONF_TOTAL_TIMEOUT = "total_timeout"
CONF_BAUD_FALLBACK = "baud_fallback"
CONF_ON_IEC_LINE = "on_iec_line"
CONF_ON_IEC_FINISHED = "on_iec_finished"

# libamis release this component is tested with. Override with libamis_source (any PlatformIO library spec,
# e.g. a different tag or "symlink:///path/to/libamis" for local development). The oldest libamis that builds is
# checked at compile time (AMIS_METER_LIBAMIS_MIN_NUM in amis_component.h).
LIBAMIS_DEFAULT_SOURCE = "https://github.com/openmeter-at/libamis.git#v0.6.1"

amis_ns = cg.esphome_ns.namespace("amis_meter")
AmisComponent = amis_ns.class_("AmisComponent", cg.Component, uart.UARTDevice)
IecLineTrigger = automation.Trigger.template(cg.std_string, cg.std_string, cg.std_string, cg.std_string)
IecFinishedTrigger = automation.Trigger.template(cg.bool_, cg.std_string, cg.std_string)
ReadIdentificationAction = amis_ns.class_("ReadIdentificationAction", automation.Action)
ReadBillingDataAction = amis_ns.class_("ReadBillingDataAction", automation.Action)
AbortIecAction = amis_ns.class_("AbortIecAction", automation.Action)

# IEC 62056-21 baud rate codes (Z) libamis may accept as the highest data rate
IEC_BAUD_CODES = {300: "0", 9600: "5", 19200: "6"}


def validate_key(value):
    """32 hex digits; spaces, colons and dashes are allowed as separators."""
    value = cv.string_strict(value)
    digits = re.sub(r"[\s:\-]", "", value)
    if not re.fullmatch(r"[0-9A-Fa-f]{32}", digits):
        raise cv.Invalid("key must be 32 hex digits (16 bytes), as shown in the Netz OÖ customer portal")
    return digits.upper()


# Newer ESPHome versions mask fields marked sensitive in frontends and config dumps.
_sensitive = getattr(cv, "sensitive", lambda validator: validator)

IEC_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_MAX_BAUD_RATE, default=300): cv.one_of(*IEC_BAUD_CODES, int=True),
        cv.Optional(CONF_REPEAT_FAST_ACK, default=False): cv.boolean,
        cv.Optional(CONF_BAUD_FALLBACK, default=False): cv.boolean,
        cv.Optional(CONF_TOTAL_TIMEOUT, default="120s"): cv.positive_time_period_milliseconds,
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AmisComponent),
            cv.Required(CONF_KEY): _sensitive(validate_key),
            cv.Optional(CONF_ONLINE_TIMEOUT, default="5s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_REPLAY_CHECK, default=True): cv.boolean,
            cv.Optional(CONF_HIGH_FREQUENCY_LOOP, default=False): cv.boolean,
            cv.Optional(CONF_LIBAMIS_SOURCE, default=LIBAMIS_DEFAULT_SOURCE): cv.string_strict,
            cv.Optional(CONF_IEC, default={}): IEC_SCHEMA,
            cv.Optional(CONF_ON_IEC_LINE): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(IecLineTrigger)}
            ),
            cv.Optional(CONF_ON_IEC_FINISHED): automation.validate_automation(
                {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(IecFinishedTrigger)}
            ),
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

# The meter's M-Bus customer interface: 9600 baud, 8 data bits, even parity, 1 stop bit
_validate_uart = uart.final_validate_device_schema(
    "amis",
    baud_rate=9600,
    require_rx=True,
    require_tx=True,
    data_bits=8,
    parity="EVEN",
    stop_bits=1,
)


def _final_validate(config):
    _validate_uart(config)
    # One libamis for the whole build: all instances (one per meter) must ask for the same one
    sources = {c[CONF_LIBAMIS_SOURCE] for c in fv.full_config.get().get("amis", [])}
    if len(sources) > 1:
        raise cv.Invalid(
            "all amis instances must use the same libamis_source (one libamis for the whole build)",
            path=[CONF_LIBAMIS_SOURCE],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    # libamis: the frame buffer only needs to hold the 101-byte AMIS frames. The define changes the class layout,
    # so it is a build flag for the whole project (a mismatch fails to link, see libamis amis_reader.h).
    cg.add_library("libamis", None, config[CONF_LIBAMIS_SOURCE])
    cg.add_build_flag("-DLIBAMIS_MAX_FRAME=128")

    cg.add(var.set_key(config[CONF_KEY]))
    if len(CORE.config.get("amis", [])) > 1:
        cg.add(var.set_log_tag(f"amis.{config[CONF_ID].id}"))
    # key of the saved quarter-hour demand maxima (one per direction: hash + 0 / + 1)
    cg.add(var.set_preference_hash(fnv1_hash(f"amis_demand_{config[CONF_ID].id}")))
    _reserve_demand_preferences()
    cg.add(var.set_online_timeout(config[CONF_ONLINE_TIMEOUT]))
    cg.add(var.set_replay_check(config[CONF_REPLAY_CHECK]))
    if config[CONF_HIGH_FREQUENCY_LOOP]:
        cg.add(var.set_high_frequency_loop(True))

    iec = config[CONF_IEC]
    cg.add(var.set_iec_max_baud_char(cg.RawExpression(f"'{IEC_BAUD_CODES[iec[CONF_MAX_BAUD_RATE]]}'")))
    cg.add(var.set_iec_repeat_fast_ack(iec[CONF_REPEAT_FAST_ACK]))
    cg.add(var.set_iec_baud_fallback(iec[CONF_BAUD_FALLBACK]))
    cg.add(var.set_iec_total_timeout(iec[CONF_TOTAL_TIMEOUT]))

    for conf in config.get(CONF_ON_IEC_LINE, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
        cg.add(var.add_on_iec_line_trigger(trigger))
        await automation.build_automation(
            trigger,
            [(cg.std_string, "obis"), (cg.std_string, "value"), (cg.std_string, "unit"), (cg.std_string, "extra")],
            conf,
        )
    for conf in config.get(CONF_ON_IEC_FINISHED, []):
        trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID])
        cg.add(var.add_on_iec_finished_trigger(trigger))
        await automation.build_automation(
            trigger, [(cg.bool_, "success"), (cg.std_string, "serial"), (cg.std_string, "error")], conf
        )


def _reserve_demand_preferences():
    """The ESP8266 checks that all saved values fit its flash store; newer ESPHome versions want them declared."""
    if not CORE.is_esp8266:
        return
    try:
        from esphome import preferences
    except ImportError:
        return
    reserve = getattr(preferences, "reserve_preferences", None)
    if reserve is not None:
        # two DemandStore (28 bytes each), always in flash so a power cut does not lose them
        reserve(2, 28, in_flash=True)


# ---- actions ----

AMIS_ACTION_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(AmisComponent)})

# Newer ESPHome versions want to know whether an action finishes synchronously; older ones do not take the argument.
_SYNC_KW = (
    {"synchronous": True} if "synchronous" in inspect.signature(automation.register_action).parameters else {}
)


async def _amis_action_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    return var


automation.register_action(
    "amis.read_identification", ReadIdentificationAction, AMIS_ACTION_SCHEMA, **_SYNC_KW
)(_amis_action_to_code)
automation.register_action(
    "amis.read_billing_data", ReadBillingDataAction, AMIS_ACTION_SCHEMA, **_SYNC_KW
)(_amis_action_to_code)
automation.register_action("amis.abort_iec", AbortIecAction, AMIS_ACTION_SCHEMA, **_SYNC_KW)(
    _amis_action_to_code
)
