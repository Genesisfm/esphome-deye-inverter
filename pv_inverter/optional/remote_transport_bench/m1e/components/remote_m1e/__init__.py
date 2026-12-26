import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import modbus
from esphome.const import CONF_ID
from esphome.core import CORE

DEPENDENCIES = ["modbus", "api"]
ns = cg.global_ns.namespace("ems_m1e")
Runtime = ns.class_("Runtime", cg.Component)
CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(Runtime),
    cv.Required("hub_id"): cv.use_id(modbus.ModbusClient),
    cv.Optional("local_evidence"): cv.lambda_,
    # Compile-only switch; no safety provider/activation is created.
    cv.Optional("compile_candidate", default=False): cv.boolean,
}).extend(cv.COMPONENT_SCHEMA)

async def to_code(config):
    if CORE.target_platform == "host":
        cg.add_define("EMS_REMOTE_TRANSPORT_BENCH")
    if config["compile_candidate"]:
        cg.add_define("EMS_M3B_FENCED_DRIVER")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    hub = await cg.get_variable(config["hub_id"])
    cg.add(var.set_hub(hub))
    if "local_evidence" in config:
        callback = await cg.process_lambda(config["local_evidence"], [(cg.JsonObject, "root")], return_type=cg.void)
        cg.add(var.set_local_evidence(callback))
