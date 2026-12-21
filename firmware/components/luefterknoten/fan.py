"""Lüfter-Entität für Home Assistant ("Raumklima"), siehe luefter_fan.h."""

import esphome.codegen as cg
from esphome.components import fan, number, select
import esphome.config_validation as cv

from . import LuefterKnoten, luefterknoten_ns

DEPENDENCIES = ["luefterknoten"]
AUTO_LOAD = ["select", "number"]

CONF_LUEFTERKNOTEN_ID = "luefterknoten_id"
CONF_BETRIEBSART = "betriebsart"
CONF_RICHTUNG = "richtung"
CONF_STAERKE = "staerke"

LuefterFan = luefterknoten_ns.class_("LuefterFan", cg.Component, fan.Fan)

CONFIG_SCHEMA = (
    # Zustand kommt aus Betriebsart/Richtung/Stärke (liegen schon im Flash): nichts zusätzlich speichern
    fan.fan_schema(LuefterFan, default_restore_mode="NO_RESTORE")
    .extend(
        {
            cv.GenerateID(CONF_LUEFTERKNOTEN_ID): cv.use_id(LuefterKnoten),
            cv.Required(CONF_BETRIEBSART): cv.use_id(select.Select),
            cv.Required(CONF_RICHTUNG): cv.use_id(select.Select),
            cv.Required(CONF_STAERKE): cv.use_id(number.Number),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await fan.new_fan(config)
    await cg.register_component(var, config)
    cg.add(var.set_parent(await cg.get_variable(config[CONF_LUEFTERKNOTEN_ID])))
    cg.add(var.set_mode_select(await cg.get_variable(config[CONF_BETRIEBSART])))
    cg.add(var.set_dir_select(await cg.get_variable(config[CONF_RICHTUNG])))
    cg.add(var.set_speed_number(await cg.get_variable(config[CONF_STAERKE])))
