# Independent diagnostic readbacks — EMS #264

Optional package based on known-good watchdog pin 6b3c7a5ebcfbb75b990c7f188919842e1c0417fd.
Add pv_inverter/optional/ems_fallback_readback.yaml alongside the standard hybrid and watchdog packages. Do not include the temporary polling-test package.

Four read-only U_WORD holding-register sensors use the existing controller: 108 max battery charge, 109 max battery discharge, 128 max battery grid charge (A); 552 raw relay word, grid relay bit 0x4 (same mapping as grid.yaml). All force_update and timeout 35s, existing controls unchanged. No writes or fallback actuator. No interpretation of 0 A as safe. Numeric sensor readings are separate from number entity requested states. ESPHome controller groups reads; verify duplicate-address handling and normal poll cadence in actual firmware. A fresh HA report is not yet a post-write acknowledgment or actual current limiting. The relay bit does not prove grid voltage or UPS capability.

Validate and compile before OTA, safely stop active battery control and ensure no pending actuator writes. After OTA, check new sensors' actual HA entity IDs, raw values, units and last_reported ages over two consecutive polls, compare to existing number entities and grid relay, verify both watchdogs remain healthy. Do not change any settings to perform this check. EMS mapping update only after confirmed actual new IDs. Maintain existing API disconnect override. Remove this optional package/revert to baseline if polling or compilation fails. No local compile or hardware test performed here.
