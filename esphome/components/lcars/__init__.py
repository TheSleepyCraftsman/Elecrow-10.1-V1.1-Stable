"""LCARS console as an ESPHome external component.

Builds the unchanged lcars_ui sources from the repo (components/lcars_ui)
and supplies the two seams they need: lcars_hal (clock, backlight, memory,
battery) and lcars_ha (values in, actions out) over ESPHome's native API.
"""
import os
import shutil

import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["lvgl", "api", "wifi", "time"]
AUTO_LOAD = ["json"]

CONF_BACKLIGHT = "backlight"
CONF_FEED_ENTITY = "feed_entity"
CONF_FEED_ATTRIBUTE = "feed_attribute"
CONF_SLEEP_AFTER = "sleep_after"
CONF_DEFAULT_BRIGHTNESS = "default_brightness"
CONF_BATTERY = "battery"

lcars_ns = cg.esphome_ns.namespace("lcars")
stc8_ns = cg.esphome_ns.namespace("stc8")
LcarsComponent = lcars_ns.class_("LcarsComponent", cg.Component)

UI_DIR = os.path.normpath(
    os.path.join(
        os.path.dirname(__file__), "..", "..", "..",
        "factory_sourcecode", "V1.1", "ESP32-P4-Adcance-10.1", "components", "lcars_ui",
    )
)

# ESPHome compiles the files in this folder, and its native ESP-IDF build does
# not pass extra include paths to them, so mirror the shared sources here
# (flat, git-ignored). components/lcars_ui stays the only copy to edit.
UI_FILES = (
    "lcars_ui.c",
    "lcars_ha_model.c",
    "port/lcars_hal_esp.c",
    "include/lcars_ui.h",
    "include/lcars_ha.h",
    "include/lcars_hal.h",
    "include/lcars_hal_esp.h",
    "fonts/lcars_font_16.c",
    "fonts/lcars_font_20.c",
    "fonts/lcars_font_26.c",
    "fonts/lcars_font_34.c",
    "fonts/lcars_font_56.c",
)


def _mirror_ui_sources():
    here = os.path.dirname(__file__)
    for rel in UI_FILES:
        src = os.path.join(UI_DIR, rel)
        dst = os.path.join(here, os.path.basename(rel))
        if not os.path.isfile(dst) or open(src, "rb").read() != open(dst, "rb").read():
            shutil.copyfile(src, dst)


if os.path.isfile(os.path.join(UI_DIR, "lcars_ui.c")):
    _mirror_ui_sources()

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(LcarsComponent),
        cv.Required(CONF_BACKLIGHT): cv.use_id(light.LightState),
        cv.Optional(CONF_FEED_ENTITY, default="sensor.lcars_panel_feed"): cv.entity_id,
        cv.Optional(CONF_FEED_ATTRIBUTE, default="payload"): cv.string,
        cv.Optional(CONF_SLEEP_AFTER, default="60s"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_DEFAULT_BRIGHTNESS, default=70): cv.int_range(min=1, max=100),
        cv.Optional(CONF_BATTERY): cv.use_id(stc8_ns.class_("STC8Battery")),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    if not os.path.isfile(os.path.join(UI_DIR, "lcars_ui.c")):
        raise cv.Invalid(f"lcars_ui sources not found at {UI_DIR}")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    bl = await cg.get_variable(config[CONF_BACKLIGHT])
    cg.add(var.set_backlight(bl))
    cg.add(var.set_feed(config[CONF_FEED_ENTITY], config[CONF_FEED_ATTRIBUTE]))
    cg.add(var.set_sleep_after(config[CONF_SLEEP_AFTER]))
    cg.add(var.set_default_brightness(config[CONF_DEFAULT_BRIGHTNESS]))
    if CONF_BATTERY in config:
        bat = await cg.get_variable(config[CONF_BATTERY])
        cg.add(var.set_battery(bat))
        cg.add_define("USE_LCARS_STC8")
