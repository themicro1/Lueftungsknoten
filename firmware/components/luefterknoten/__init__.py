"""Lüfterknoten: Richtungs- und Stärkesteuerung mit RS-485-Abstimmung.

Ein Projekt für alle Knoten. Adresse, Zone und Richtungstausch werden zur Laufzeit aus Home
Assistant gesetzt (siehe common/steuerung.yaml) und im Flash gehalten. Der Gerätetyp (Twin/Single)
steht ab 2.9.0 in der Gerätedatei (device_type).
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.components import i2c, number, output, select, sensor, switch, text, uart
from esphome.const import CONF_ADDRESS, CONF_ID, CONF_NUMBER, CONF_OUTPUT, CONF_TEXT

DEPENDENCIES = ["uart"]


def AUTO_LOAD(config):
    """Aktionen "konfiguration"/"einstellen" (settings) brauchen JSON und alle Entitätsarten der Einstellungen."""
    if config and CONF_SETTINGS in config:
        return ["i2c", "json", "number", "select", "switch", "text"]
    return []


CODEOWNERS = []

luefterknoten_ns = cg.esphome_ns.namespace("luefterknoten")
Einstellungen = luefterknoten_ns.class_("Einstellungen")
LuefterKnoten = luefterknoten_ns.class_("LuefterKnoten", cg.Component, uart.UARTDevice)

CONF_FLOOR = "floor"
CONF_DE_PIN = "de_pin"
CONF_SUPPLY_OUTPUT = "supply_output"
CONF_FAN1 = "fan1"
CONF_FAN2 = "fan2"
CONF_DIR1 = "dir1"
CONF_DIR2 = "dir2"
CONF_INNER = "inner_temperature"
CONF_OUTER = "outer_temperature"
CONF_FAULT_PIN = "fault_pin"
CONF_DEFAULT_SPEED = "default_speed"
CONF_FIXED_PERIOD = "fixed_period"
CONF_ADAPTIVE = "adaptive"
CONF_MIN_PERIOD = "min_period"
CONF_MAX_PERIOD = "max_period"
CONF_THRESHOLD = "threshold"
CONF_MIN_DELTA = "min_delta"
CONF_STOP_TIME = "stop_time"
CONF_DEAD_TIME = "dead_time"
CONF_RAMP_RATE = "ramp_rate"
CONF_COMP_MAX = "compensation_max"
CONF_FALLBACK = "fallback_speed"
CONF_FAULT_RETRY = "fault_retry"
CONF_TWIN_FLOW = "twin_fan_flow"
CONF_IDENTIFY_SPEED = "identify_speed"
CONF_IDENTIFY_DURATION = "identify_duration"
CONF_VOLTAGE_CONTROL = "voltage_control"
CONF_SPEED_CONTROL = "speed_control"
CONF_MIN_VOLTAGE = "min_voltage"
CONF_MIN_VOLTAGE_LEVEL = "min_voltage_level"
CONF_PWM_VOLTAGE = "pwm_voltage"
CONF_REFERENCE = "reference"
CONF_R_TOP = "r_top"
CONF_R_BOTTOM = "r_bottom"
CONF_R_INJECT = "r_inject"
CONF_DIODE = "diode"
CONF_DIODE_VF = "diode_vf"
CONF_DIODE_N = "diode_n"
CONF_GPIO_VOLTAGE = "gpio_voltage"
CONF_PAIRING = "pairing"
CONF_BOOST_MAX = "boost_max_duration"
CONF_DEVICE_TYPE = "device_type"
CONF_STOP_TIME_MAX = "stop_time_max"
CONF_PWM_FREQUENCY = "pwm_frequency"
CONF_MODULES = "modules"
CONF_ROOM_TEMPERATURE = "room_temperature"
CONF_ROOM_HUMIDITY = "room_humidity"
CONF_COMPONENT = "component"
CONF_NAME = "name"
CONF_SETTINGS = "settings"
CONF_SETTINGS_ID = "settings_id"
CONF_I2C_ID = "i2c_id"
CONF_KEY = "key"
CONF_RESTART = "restart"
CONF_SELECT = "select"
CONF_SWITCH = "switch"

# Gerätetyp: Anzahl der Lüfter. offen (ab 2.12.0) = in der Integration bestätigen, bis dahin Lüfter aus
DEVICE_TYPES = {
    "offen": 1,
    "twin": 2,
    "single": 1,
}

# Wer mit wem die Richtung wechselt (Single-Geräte; ein Twin entscheidet immer für sich)
PAIRING = {
    "frei": 0,
    "free": 0,
    "paare": 1,
    "pairs": 1,
    "gemeinsam": 2,
    "together": 2,
}

FAN_SCHEMA = cv.Schema(
    {
        # DIR1 gilt als Zuluft; vertauschen lässt sich das zur Laufzeit (set_dir_swap).
        # PWM-fähige Ausgänge (ledc): die Stärke wird über den MOSFET der Richtung getaktet.
        cv.Required(CONF_DIR1): cv.use_id(output.FloatOutput),
        cv.Required(CONF_DIR2): cv.use_id(output.FloatOutput),
        cv.Optional(CONF_INNER): cv.use_id(sensor.Sensor),
        cv.Optional(CONF_OUTER): cv.use_id(sensor.Sensor),
    }
)

PERCENT = cv.float_range(min=0.0, max=100.0)

# Zusatzmodule (Sensoren am I2C, BLE): jedes Paket in common/ meldet sich hier an, damit die Diagnose
# "Sensoren" zeigt, was eingebunden ist und ob es beim Start gefunden wurde.
MODULE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.string_strict,
        cv.Required(CONF_COMPONENT): cv.use_id(cg.Component),
    }
)


# Einstellung, die die Integration über die Aktionen "konfiguration" und "einstellen" liest und ändert
_SETTING_TYPES = {
    CONF_NUMBER: number.Number,
    CONF_SELECT: select.Select,
    CONF_SWITCH: switch.Switch,
    CONF_TEXT: text.Text,
}
SETTING_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_KEY): cv.string_strict,
            **{cv.Optional(key): cv.use_id(typ) for key, typ in _SETTING_TYPES.items()},
            cv.Optional(CONF_RESTART, default=False): cv.boolean,  # wirkt erst nach einem Neustart
        }
    ),
    cv.has_exactly_one_key(*_SETTING_TYPES),
)


# Drehzahl über die Spannung des Lüfter-Wandlers (U2, LM76003): ein gefilterter PWM-Ausgang speist
# über einen Widerstand (optional mit Diode) Strom in den FB-Knoten und verschiebt so die Ausgangsspannung.
VOLTAGE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_OUTPUT): cv.use_id(output.FloatOutput),
        cv.Optional(CONF_MIN_VOLTAGE, default=7.5): cv.float_range(min=3.0, max=20.0),
        # diese Stärke ergibt die Mindestspannung, darunter bleibt es dabei; darüber linear bis 100 %
        cv.Optional(CONF_MIN_VOLTAGE_LEVEL, default=20.0): cv.float_range(min=0.0, max=99.0),
        # nur bei speed_control: pwm – feste Lüfterspannung beim Takten (weglassen = höchste)
        cv.Optional(CONF_PWM_VOLTAGE): cv.float_range(min=3.0, max=20.0),
        cv.Optional(CONF_REFERENCE, default=1.0): cv.positive_float,  # FB-Referenz LM76003
        cv.Optional(CONF_R_TOP, default="142kOhm"): cv.resistance,  # R3
        cv.Optional(CONF_R_BOTTOM, default="12kOhm"): cv.resistance,  # R4 (umgebaut von 10k)
        cv.Optional(CONF_R_INJECT, default="57kOhm"): cv.resistance,  # Filter 10k + 47k
        cv.Optional(CONF_DIODE, default=False): cv.boolean,
        # nur mit Diode: Flussspannung bei 50 µA und Emissionskoeffizient (1N4148: 0,45 V, 1,75)
        cv.Optional(CONF_DIODE_VF, default=0.45): cv.float_range(min=0.05, max=1.0),
        cv.Optional(CONF_DIODE_N, default=1.75): cv.float_range(min=1.0, max=2.5),
        cv.Optional(CONF_GPIO_VOLTAGE, default=3.3): cv.positive_float,
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LuefterKnoten),
            # Startwerte; im Betrieb kommen Adresse und Zone aus den gespeicherten Einstellungen
            cv.Optional(CONF_ADDRESS, default=0): cv.int_range(min=0, max=14),
            cv.Optional(CONF_FLOOR, default=0): cv.int_range(min=0, max=255),
            cv.Required(CONF_DE_PIN): pins.gpio_output_pin_schema,
            # ENUV von U6 (TPS25921): Versorgung der Lüfter ein/aus
            cv.Required(CONF_SUPPLY_OUTPUT): cv.use_id(output.BinaryOutput),
            cv.Required(CONF_FAN1): FAN_SCHEMA,
            cv.Optional(CONF_FAN2): FAN_SCHEMA,
            # FLT von U6 (TPS25921), low-aktiv, externer Pull-up
            cv.Optional(CONF_FAULT_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_DEFAULT_SPEED, default=40.0): PERCENT,
            cv.Optional(CONF_FIXED_PERIOD, default="70s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_ADAPTIVE, default=True): cv.boolean,
            cv.Optional(CONF_MIN_PERIOD, default="45s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_MAX_PERIOD, default="120s"): cv.positive_time_period_milliseconds,
            # frei: Partner je Wechsel neu; paare: feste Paare nach Adresse; gemeinsam: alle Single-Geräte
            cv.Optional(CONF_PAIRING, default="frei"): cv.one_of(*PAIRING, lower=True),
            # Abfall der Luft hinter dem Speicher (K), der 100 % Wechselbedarf entspricht
            cv.Optional(CONF_THRESHOLD, default=1.5): cv.positive_float,
            cv.Optional(CONF_MIN_DELTA, default=3.0): cv.positive_float,
            cv.Optional(CONF_DEVICE_TYPE, default="offen"): cv.one_of(*DEVICE_TYPES, lower=True),
            # Auslauf vor dem Richtungswechsel: stop_time bis 30 % Stärke, darüber gleichmäßig bis stop_time_max
            # bei 100 % (ab 2.9.0; weggelassen = immer stop_time)
            cv.Optional(CONF_STOP_TIME, default="2s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_STOP_TIME_MAX): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_DEAD_TIME, default="500ms"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_RAMP_RATE, default=20.0): cv.positive_float,
            cv.Optional(CONF_COMP_MAX, default=80.0): PERCENT,
            cv.Optional(CONF_FALLBACK, default=30.0): PERCENT,
            cv.Optional(CONF_FAULT_RETRY, default="60s"): cv.positive_time_period_milliseconds,
            # Durchsatz eines Twin-Lüfters in % eines Single-Geräts (beide zusammen ~ ein Single)
            cv.Optional(CONF_TWIN_FLOW, default=50): cv.int_range(min=1, max=200),
            cv.Optional(CONF_IDENTIFY_SPEED, default=80.0): PERCENT,
            cv.Optional(CONF_IDENTIFY_DURATION, default="15s"): cv.positive_time_period_milliseconds,
            # Boost endet spätestens nach dieser Zeit von selbst (0s = nie), falls das Aus aus Home Assistant fehlt
            cv.Optional(CONF_BOOST_MAX, default="8h"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_VOLTAGE_CONTROL): VOLTAGE_SCHEMA,
            # Drehzahl über die Lüfterspannung (braucht voltage_control) oder über PWM der MOSFETs
            cv.Optional(CONF_SPEED_CONTROL): cv.one_of("spannung", "voltage", "pwm", lower=True),
            # nur zur Anzeige in der Diagnose "Konfiguration": Takt der Richtungs-MOSFETs (steht an den ledc-Ausgängen)
            cv.Optional(CONF_PWM_FREQUENCY): cv.frequency,
            cv.GenerateID(CONF_SETTINGS_ID): cv.declare_id(Einstellungen),
            cv.Optional(CONF_SETTINGS): cv.ensure_list(SETTING_SCHEMA),
            # Bus der Zusatzsensoren, um sie beim Start zu suchen
            cv.Optional(CONF_I2C_ID): cv.use_id(i2c.I2CBus),
            cv.Optional(CONF_MODULES, default=[]): cv.ensure_list(MODULE_SCHEMA),
            # Raumsensor des Knotens (setzt das Sensorpaket SHT45/SCD41): Temperatur als Bezug für den
            # Wärmebereitstellungsgrad (ab 2.9.2), Temperatur und Feuchte für die Raumlogik (ab 2.10.0).
            # Ohne eigenen Sensor nimmt der Knoten die Raumwerte, die Home Assistant über die Aktion "raumwerte" sendet.
            cv.Optional(CONF_ROOM_TEMPERATURE): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_ROOM_HUMIDITY): cv.use_id(sensor.Sensor),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


def _speed_control_check(config):
    if CONF_STOP_TIME_MAX in config and config[CONF_STOP_TIME_MAX] < config[CONF_STOP_TIME]:
        raise cv.Invalid(f"{CONF_STOP_TIME_MAX} darf nicht kürzer sein als {CONF_STOP_TIME}")
    mode = config.get(CONF_SPEED_CONTROL)
    if mode is None:
        mode = "spannung" if CONF_VOLTAGE_CONTROL in config else "pwm"
        config[CONF_SPEED_CONTROL] = mode
    if mode in ("spannung", "voltage") and CONF_VOLTAGE_CONTROL not in config:
        raise cv.Invalid(f"{CONF_SPEED_CONTROL}: {mode} braucht einen {CONF_VOLTAGE_CONTROL}-Block")
    return config


CONFIG_SCHEMA = cv.All(CONFIG_SCHEMA, _speed_control_check)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "luefterknoten", require_tx=True, require_rx=True
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    de_pin = await cg.gpio_pin_expression(config[CONF_DE_PIN])
    cg.add(var.set_de_pin(de_pin))
    supply = await cg.get_variable(config[CONF_SUPPLY_OUTPUT])
    cg.add(var.set_supply(supply))

    for idx, key in ((0, CONF_FAN1), (1, CONF_FAN2)):
        if key not in config:
            continue
        fan = config[key]
        dir1 = await cg.get_variable(fan[CONF_DIR1])
        dir2 = await cg.get_variable(fan[CONF_DIR2])
        inner = await cg.get_variable(fan[CONF_INNER]) if CONF_INNER in fan else cg.nullptr
        outer = await cg.get_variable(fan[CONF_OUTER]) if CONF_OUTER in fan else cg.nullptr
        cg.add(var.set_fan(idx, dir1, dir2, inner, outer))

    cg.add(var.set_fan_count(DEVICE_TYPES[config[CONF_DEVICE_TYPE]]))
    if config[CONF_DEVICE_TYPE] == "offen":
        cg.add(var.set_type_confirmed(False))

    if CONF_FAULT_PIN in config:
        fault_pin = await cg.gpio_pin_expression(config[CONF_FAULT_PIN])
        cg.add(var.set_fault_pin(fault_pin))

    cg.add(var.set_address(config[CONF_ADDRESS]))
    cg.add(var.set_floor(config[CONF_FLOOR]))
    cg.add(var.set_default_speed(config[CONF_DEFAULT_SPEED]))
    cg.add(var.set_fixed_period(config[CONF_FIXED_PERIOD].total_milliseconds))
    cg.add(var.set_adaptive(config[CONF_ADAPTIVE]))
    cg.add(var.set_min_period(config[CONF_MIN_PERIOD].total_milliseconds))
    cg.add(var.set_max_period(config[CONF_MAX_PERIOD].total_milliseconds))
    cg.add(var.set_threshold(config[CONF_THRESHOLD]))
    cg.add(var.set_switch_mode(PAIRING[config[CONF_PAIRING]]))
    cg.add(var.set_min_delta(config[CONF_MIN_DELTA]))
    cg.add(var.set_stop_time(config[CONF_STOP_TIME].total_milliseconds))
    stop_max = config.get(CONF_STOP_TIME_MAX, config[CONF_STOP_TIME])
    cg.add(var.set_stop_time_max(stop_max.total_milliseconds))
    cg.add(var.set_dead_time(config[CONF_DEAD_TIME].total_milliseconds))
    cg.add(var.set_ramp_rate(config[CONF_RAMP_RATE]))
    cg.add(var.set_compensation_max(config[CONF_COMP_MAX]))
    cg.add(var.set_fallback_speed(config[CONF_FALLBACK]))
    cg.add(var.set_fault_retry(config[CONF_FAULT_RETRY].total_milliseconds))
    cg.add(var.set_twin_fan_flow(config[CONF_TWIN_FLOW]))
    cg.add(var.set_identify_speed(config[CONF_IDENTIFY_SPEED]))
    cg.add(var.set_identify_duration(config[CONF_IDENTIFY_DURATION].total_milliseconds))
    cg.add(var.set_boost_max_duration(config[CONF_BOOST_MAX].total_milliseconds))

    if CONF_VOLTAGE_CONTROL in config:
        vc = config[CONF_VOLTAGE_CONTROL]
        vout = await cg.get_variable(vc[CONF_OUTPUT])
        cg.add(
            var.set_voltage_control(
                vout,
                vc[CONF_REFERENCE],
                vc[CONF_R_TOP],
                vc[CONF_R_BOTTOM],
                vc[CONF_R_INJECT],
                vc[CONF_DIODE],
                vc[CONF_DIODE_VF],
                vc[CONF_DIODE_N],
                vc[CONF_GPIO_VOLTAGE],
            )
        )
        cg.add(var.set_min_voltage(vc[CONF_MIN_VOLTAGE]))
        cg.add(var.set_min_voltage_level(vc[CONF_MIN_VOLTAGE_LEVEL]))
        if CONF_PWM_VOLTAGE in vc:
            cg.add(var.set_pwm_voltage(vc[CONF_PWM_VOLTAGE]))
    cg.add(var.set_speed_pwm(config[CONF_SPEED_CONTROL] == "pwm"))
    if CONF_PWM_FREQUENCY in config:
        cg.add(var.set_pwm_frequency(config[CONF_PWM_FREQUENCY]))
    for mod in config[CONF_MODULES]:
        comp = await cg.get_variable(mod[CONF_COMPONENT])
        cg.add(var.add_module(mod[CONF_NAME], comp))
    if CONF_ROOM_TEMPERATURE in config:
        room = await cg.get_variable(config[CONF_ROOM_TEMPERATURE])
        cg.add(var.set_room_temperature(room))
    if CONF_ROOM_HUMIDITY in config:
        hum = await cg.get_variable(config[CONF_ROOM_HUMIDITY])
        cg.add(var.set_room_humidity(hum))

    if CONF_SETTINGS in config:
        cg.add_define("USE_LUEFTERKNOTEN_EINSTELLUNGEN")
        settings = cg.new_Pvariable(config[CONF_SETTINGS_ID])
        cg.add(settings.set_parent(var))
        if CONF_I2C_ID in config:
            cg.add(settings.set_bus(await cg.get_variable(config[CONF_I2C_ID])))
        for item in config[CONF_SETTINGS]:
            entity = await cg.get_variable(item[next(k for k in _SETTING_TYPES if k in item)])
            cg.add(settings.add(item[CONF_KEY], entity, item[CONF_RESTART]))
