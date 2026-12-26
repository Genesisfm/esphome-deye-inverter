import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import modbus
from esphome.const import CONF_ID

DEPENDENCIES = ["modbus"]
ns = cg.global_ns.namespace("ems_m1c")
Runtime = ns.class_("Runtime", cg.Component)
CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(Runtime),
    cv.Required("hub_id"): cv.use_id(modbus.ModbusClient),
}).extend(cv.COMPONENT_SCHEMA)

async def to_code(config):
    cg.add_define("EMS_REMOTE_TRANSPORT_BENCH")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    hub = await cg.get_variable(config["hub_id"])
    cg.add(var.set_hub(hub))
