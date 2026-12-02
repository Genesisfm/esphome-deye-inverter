# Local ESP fallback Shadow — EMS #264

Optional package on base 19331ed6f5825d92632d71183d30643abdf6f9fe. Include after the normal hybrid,
ems_watchdog.yaml and ems_fallback_readback.yaml. No changes to those packages,
existing controls, timers, reboots or API disconnect overrides.

Every second the ESP evaluates local monotonic timestamps, without consulting
HA to execute the loop. It reuses the already tested diagnostic heartbeat
(2 distinct tokens, age <15s), CCL/DCL Modbus timestamps (<30s), and four
read-only callbacks with independent <30s age and integer U_WORD checks.
Invalid raw values clear validity; expired flags clear to prevent resurrection
across normal millis rollover. Filter-generated NaN is not a fresh raw sample.

BOOT_LOCKED starts with no authorization. FAULT_LOCKED means at least one
fault bit is active. RECOVERY_LOCKED means observed communication and relay
are currently valid; NOT that the batteries, UPS or current limits are safe.
The Locked sensor is always true, no production reset/ack/arm endpoint.
No write request, no 0 A semantics, no automatic changes to TOU, grid,
charging, discharging or UPS. Existing actuator paths are not physically
interlocked by this diagnostic; do not interpret "Locked" as an actual stop.

Fault mask:
1 heartbeat invalid/stale; 2 CCL/DCL Modbus observations stale;
4 reg108 missing/stale; 8 reg109; 16 reg128; 32 reg552;
64 fresh relay word with bit 0x4 clear (not proof of actual grid outage).
Multiple bits add. Last fault mask retains last nonzero combination;
latched fault mask ORs all observed faults since boot (including startup);
episodes counts transitions into faults, including startup; transitions
counts changes of mask, including first evaluation; ticks advances locally.
All counters RAM only, reset on reboot, float diagnostic export precision
limits for long sessions. No persistent event journal on the ESP.
Log only mask transitions; no credentials or tokens.

No independent direct JK data, actual CAN-frame freshness, pack safety,
grid voltage, hardware protection or actuator ownership is proven.
HA/EMS loss is observable by heartbeat timeout, not independently
distinguishable. A stopped ESP cannot perform the loop. Loop deadlines
not guaranteed by real-time certification; 1s scheduling jitter applies.
Native UPS must remain governed by validated independent BMS protection.

Host scenario test: python3 pv_inverter/optional/test_ems_local_fallback.py
(requires g++). Extracts actual callback and interval lambdas, tests startup,
loss, recovery locked, invalid readings, grid mask, uint32 rollover,
counters and absence of actuator surface. Host test is not ESPHome validation
or actual ESP-IDF build. Before OTA validate/compile actual installation.
After OTA check state, mask, ticks, both watchdogs, four readbacks. Then
bounded communication interruption with prearranged rollback; confirm
local retained fault/counters and recovery locked without reboot.
Do not repeat full commissioning or wait hours. Do not remove independent
hardware safeguards or issue real writes for these tests.
