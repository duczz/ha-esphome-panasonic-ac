from esphome.const import (
    CONF_TYPE,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_POWER,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_WATT,
)
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart, climate, sensor, select, switch, binary_sensor, number

AUTO_LOAD = ["switch", "sensor", "select", "binary_sensor", "number"]
DEPENDENCIES = ["uart"]

panasonic_ac_ns = cg.esphome_ns.namespace("panasonic_ac")
PanasonicAC = panasonic_ac_ns.class_(
    "PanasonicAC", cg.Component, uart.UARTDevice, climate.Climate
)
panasonic_ac_cnt_ns = panasonic_ac_ns.namespace("CNT")
PanasonicACCNT = panasonic_ac_cnt_ns.class_("PanasonicACCNT", PanasonicAC)
panasonic_ac_wlan_ns = panasonic_ac_ns.namespace("WLAN")
PanasonicACWLAN = panasonic_ac_wlan_ns.class_("PanasonicACWLAN", PanasonicAC)

PanasonicACSwitch = panasonic_ac_ns.class_(
    "PanasonicACSwitch", switch.Switch, cg.Component
)
PanasonicACSelect = panasonic_ac_ns.class_(
    "PanasonicACSelect", select.Select, cg.Component
)
PanasonicACNumber = panasonic_ac_ns.class_(
    "PanasonicACNumber", number.Number, cg.Component
)


CONF_HORIZONTAL_SWING_SELECT = "horizontal_swing_select"
CONF_VERTICAL_SWING_SELECT = "vertical_swing_select"
CONF_OUTSIDE_TEMPERATURE = "outside_temperature"
CONF_OUTSIDE_TEMPERATURE_OFFSET = "outside_temperature_offset"
CONF_OUTSIDE_TEMPERATURE_OFFSET_NUMBER = "outside_temperature_offset_number"
CONF_CURRENT_TEMPERATURE_SENSOR = "current_temperature_sensor"
CONF_CURRENT_TEMPERATURE_OFFSET = "current_temperature_offset"
CONF_CURRENT_TEMPERATURE_OFFSET_NUMBER = "current_temperature_offset_number"
CONF_NANOEX_SWITCH = "nanoex_switch"
CONF_ECO_SWITCH = "eco_switch"
CONF_ECONAVI_SWITCH = "econavi_switch"
CONF_MILD_DRY_SWITCH = "mild_dry_switch"
CONF_HEAT_8_15_SWITCH = "heat_8_15_switch"
CONF_CURRENT_POWER_CONSUMPTION = "current_power_consumption"
CONF_INSIDE_TEMPERATURE = "inside_temperature"
CONF_DEFROST_SENSOR = "defrost_sensor"
CONF_CONNECTION_SENSOR = "connection_sensor"
CONF_COMPRESSOR_ACTION = "compressor_action"
CONF_COMMAND_RETRIES = "command_retries"
CONF_COMMAND_CONFIRM_DELAY = "command_confirm_delay"
CONF_WLAN = "wlan"
CONF_CNT = "cnt"

HORIZONTAL_SWING_OPTIONS = ["auto", "left", "left_center", "center", "right_center", "right"]

VERTICAL_SWING_OPTIONS = ["swing", "auto", "up", "up_center", "center", "down_center", "down"]

# CN-WLAN has no known position values for these, the climate swing mode does the same
WLAN_UNSUPPORTED_SWING_OPTIONS = ["swing", "auto"]


def swing_options(config, options):
    if config[CONF_TYPE] == CONF_WLAN:
        return [o for o in options if o not in WLAN_UNSUPPORTED_SWING_OPTIONS]
    return options


SWITCH_SCHEMA = switch.switch_schema(PanasonicACSwitch, block_inverted=True).extend(cv.COMPONENT_SCHEMA)

SELECT_SCHEMA = select.select_schema(PanasonicACSelect)

NUMBER_SCHEMA = number.number_schema(PanasonicACNumber, unit_of_measurement=UNIT_CELSIUS)

PANASONIC_COMMON_SCHEMA = {
    cv.Optional(CONF_HORIZONTAL_SWING_SELECT): SELECT_SCHEMA,
    cv.Optional(CONF_VERTICAL_SWING_SELECT): SELECT_SCHEMA,
    cv.Optional(CONF_OUTSIDE_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_INSIDE_TEMPERATURE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    cv.Optional(CONF_DEFROST_SENSOR): binary_sensor.binary_sensor_schema(),
    cv.Optional(CONF_CONNECTION_SENSOR): binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_CONNECTIVITY,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    cv.Optional(CONF_NANOEX_SWITCH): SWITCH_SCHEMA,
    cv.Optional(CONF_OUTSIDE_TEMPERATURE_OFFSET): cv.int_range(min=-15, max=15),
    cv.Optional(CONF_CURRENT_TEMPERATURE_OFFSET): cv.int_range(min=-15, max=15),
    cv.Optional(CONF_CURRENT_TEMPERATURE_OFFSET_NUMBER): NUMBER_SCHEMA,
    cv.Optional(CONF_OUTSIDE_TEMPERATURE_OFFSET_NUMBER): NUMBER_SCHEMA,
}

PANASONIC_CNT_SCHEMA = {
    cv.Optional(CONF_COMPRESSOR_ACTION, default=False): cv.boolean,
    cv.Optional(CONF_COMMAND_RETRIES, default=5): cv.int_range(min=0, max=10),
    cv.Optional(CONF_COMMAND_CONFIRM_DELAY, default="1s"): cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(min=cv.TimePeriod(milliseconds=250), max=cv.TimePeriod(seconds=5)),
    ),
    cv.Optional(CONF_ECO_SWITCH): SWITCH_SCHEMA,
    cv.Optional(CONF_ECONAVI_SWITCH): SWITCH_SCHEMA,
    cv.Optional(CONF_MILD_DRY_SWITCH): SWITCH_SCHEMA,
    cv.Optional(CONF_HEAT_8_15_SWITCH): SWITCH_SCHEMA,
    cv.Optional(CONF_CURRENT_TEMPERATURE_SENSOR): cv.use_id(sensor.Sensor),
    cv.Optional(CONF_CURRENT_POWER_CONSUMPTION): sensor.sensor_schema(
        unit_of_measurement=UNIT_WATT,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_POWER,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
}

CONFIG_SCHEMA = cv.typed_schema(
    {
        CONF_WLAN: climate.climate_schema(PanasonicACWLAN).extend(PANASONIC_COMMON_SCHEMA).extend(uart.UART_DEVICE_SCHEMA),
        CONF_CNT: climate.climate_schema(PanasonicACCNT).extend(PANASONIC_COMMON_SCHEMA).extend(PANASONIC_CNT_SCHEMA).extend(uart.UART_DEVICE_SCHEMA),
    }
)


# Both protocols only work with 9600 baud 8E1, with anything else the AC never answers
FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "panasonic_ac", baud_rate=9600, data_bits=8, parity="EVEN", stop_bits=1
)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    if CONF_HORIZONTAL_SWING_SELECT in config:
        conf = config[CONF_HORIZONTAL_SWING_SELECT]
        swing_select = await select.new_select(conf, options=swing_options(config, HORIZONTAL_SWING_OPTIONS))
        await cg.register_component(swing_select, conf)
        cg.add(var.set_horizontal_swing_select(swing_select))

    if CONF_VERTICAL_SWING_SELECT in config:
        conf = config[CONF_VERTICAL_SWING_SELECT]
        swing_select = await select.new_select(conf, options=swing_options(config, VERTICAL_SWING_OPTIONS))
        await cg.register_component(swing_select, conf)
        cg.add(var.set_vertical_swing_select(swing_select))

    if CONF_OUTSIDE_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_OUTSIDE_TEMPERATURE])
        cg.add(var.set_outside_temperature_sensor(sens))

    if CONF_INSIDE_TEMPERATURE in config:
        sens = await sensor.new_sensor(config[CONF_INSIDE_TEMPERATURE])
        cg.add(var.set_inside_temperature_sensor(sens))

    if CONF_DEFROST_SENSOR in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_DEFROST_SENSOR])
        cg.add(var.set_defrost_sensor(sens))

    if CONF_CONNECTION_SENSOR in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_CONNECTION_SENSOR])
        cg.add(var.set_connection_sensor(sens))

    if CONF_OUTSIDE_TEMPERATURE_OFFSET in config:
        cg.add(var.set_outside_temperature_offset(config[CONF_OUTSIDE_TEMPERATURE_OFFSET]))

    for s in [CONF_ECO_SWITCH, CONF_NANOEX_SWITCH, CONF_MILD_DRY_SWITCH, CONF_ECONAVI_SWITCH, CONF_HEAT_8_15_SWITCH]:
        if s in config:
            conf = config[s]
            a_switch = await switch.new_switch(conf)
            await cg.register_component(a_switch, conf)
            cg.add(getattr(var, f"set_{s}")(a_switch))

    if CONF_CURRENT_TEMPERATURE_SENSOR in config:
        sens = await cg.get_variable(config[CONF_CURRENT_TEMPERATURE_SENSOR])
        cg.add(var.set_current_temperature_sensor(sens))

    if CONF_CURRENT_TEMPERATURE_OFFSET in config:
        cg.add(var.set_current_temperature_offset(config[CONF_CURRENT_TEMPERATURE_OFFSET]))

    if CONF_COMPRESSOR_ACTION in config:
        cg.add(var.set_compressor_action(config[CONF_COMPRESSOR_ACTION]))

    if CONF_COMMAND_RETRIES in config:
        cg.add(var.set_command_retries(config[CONF_COMMAND_RETRIES]))

    if CONF_COMMAND_CONFIRM_DELAY in config:
        cg.add(var.set_command_confirm_delay(config[CONF_COMMAND_CONFIRM_DELAY]))

    if CONF_CURRENT_POWER_CONSUMPTION in config:
        sens = await sensor.new_sensor(config[CONF_CURRENT_POWER_CONSUMPTION])
        cg.add(var.set_current_power_consumption_sensor(sens))

    if CONF_CURRENT_TEMPERATURE_OFFSET_NUMBER in config:
        conf = config[CONF_CURRENT_TEMPERATURE_OFFSET_NUMBER]
        num = await number.new_number(conf, min_value=-15, max_value=15, step=1)
        await cg.register_component(num, conf)
        cg.add(var.set_current_temperature_offset_number(num))

    if CONF_OUTSIDE_TEMPERATURE_OFFSET_NUMBER in config:
        conf = config[CONF_OUTSIDE_TEMPERATURE_OFFSET_NUMBER]
        num = await number.new_number(conf, min_value=-15, max_value=15, step=1)
        await cg.register_component(num, conf)
        cg.add(var.set_outside_temperature_offset_number(num))
