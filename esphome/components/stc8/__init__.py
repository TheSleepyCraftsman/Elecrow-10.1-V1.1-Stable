"""STC8H1K battery co-processor on the Elecrow CrowPanel Advance (I2C 0x2F).

Registers 0x00..0x0B hold the factory Battery_info_t, read one byte at a time
like the factory BSP. The chip's percentage is voltage-based and jumps ~20
points when the charger is plugged in, so `battery_level` is a smoothed
estimate (same rules as the claude-lcars firmware); `raw_level` is the chip's
own figure.

No low-battery shutdown on purpose. On 2026-12-13 a test build that called
esp_deep_sleep_start() on this board (rev 1.3 engineering-sample P4) left the
P4 dead: no ROM output, no download mode, and it overheats whenever it leaves
reset. Do not add deep sleep here. If a cutoff is ever needed, blank the
backlight and idle instead.
"""
import esphome.codegen as cg
from esphome.components import binary_sensor, i2c, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_BATTERY_LEVEL,
    CONF_BATTERY_VOLTAGE,
    CONF_ID,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_BATTERY_CHARGING,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_PERCENT,
    UNIT_VOLT,
)

DEPENDENCIES = ["i2c"]
AUTO_LOAD = ["sensor", "binary_sensor"]

CONF_RAW_LEVEL = "raw_level"
CONF_CHARGING = "charging"
CONF_CHARGE_RATE = "charge_rate"
CONF_CHARGE_INFLATION = "charge_inflation"

stc8_ns = cg.esphome_ns.namespace("stc8")
STC8Battery = stc8_ns.class_("STC8Battery", cg.PollingComponent, i2c.I2CDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(STC8Battery),
            cv.Optional(CONF_BATTERY_LEVEL): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_BATTERY,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_RAW_LEVEL): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                accuracy_decimals=0,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_BATTERY_VOLTAGE): sensor.sensor_schema(
                unit_of_measurement=UNIT_VOLT,
                accuracy_decimals=2,
                device_class=DEVICE_CLASS_VOLTAGE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_CHARGING): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_BATTERY_CHARGING,
            ),
            # %/min while charging (~2.5 h empty to full); tune to the pack
            cv.Optional(CONF_CHARGE_RATE, default=0.7): cv.positive_float,
            # points the chip reads high while charging (measured on this unit)
            cv.Optional(CONF_CHARGE_INFLATION, default=20): cv.int_range(min=0, max=50),
        }
    )
    .extend(cv.polling_component_schema("15s"))
    .extend(i2c.i2c_device_schema(0x2F))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await i2c.register_i2c_device(var, config)
    cg.add(var.set_charge_rate(config[CONF_CHARGE_RATE]))
    cg.add(var.set_charge_inflation(config[CONF_CHARGE_INFLATION]))
    if c := config.get(CONF_BATTERY_LEVEL):
        cg.add(var.set_level_sensor(await sensor.new_sensor(c)))
    if c := config.get(CONF_RAW_LEVEL):
        cg.add(var.set_raw_level_sensor(await sensor.new_sensor(c)))
    if c := config.get(CONF_BATTERY_VOLTAGE):
        cg.add(var.set_voltage_sensor(await sensor.new_sensor(c)))
    if c := config.get(CONF_CHARGING):
        cg.add(var.set_charging_sensor(await binary_sensor.new_binary_sensor(c)))
