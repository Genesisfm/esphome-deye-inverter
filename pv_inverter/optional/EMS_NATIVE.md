# Native TOU on the EMS ESP32-S3

For the three-phase low-voltage Deye installation with stock ESPHome 2026.12.3.
This profile uses the normal Deye controls and the existing EMS writer.
It adds no Remote Mode writer. It removes the supervised trial receiver,
patched Modbus stack, proof packets, arm buttons and test-specific actions.

## Upgrade while idle

1. Close any outstanding action or recovery using the matching **old** EMS and firmware.
   Confirm native TOU and actual power independently. If the owner, mode or
   recovery is unknown, keep the current pairing and independent stop available.
   A firmware change cannot recover a running trial. The last trial code is
   [preserved in Git](https://github.com/Genesisfm/esphome-deye-inverter/tree/0556dd03ba2cee7e75b949f2aa43b17a2e2d30a3).
2. Keep automation stopped, no pending writes, and save the working configuration
   and firmware for rollback. Use the paired EMS that supports native maintenance.
3. Replace the existing hybrid and EMS package file list by **one** file from the
   same repository at the reviewed commit. Preserve all unrelated packages and local
   secrets, substitutions, encryption, pin assignments and current limits.
   This example is the package portion only. Replace the placeholder by the
   commit SHA before validating.

   ```yaml
   packages:
     deye:
       url: https://github.com/Genesisfm/esphome-deye-inverter
       ref: "<reviewed-native-commit>"
       files:
         - pv_inverter/deye_hybrid_3p_lv_ems.yaml
   ```

4. Remove the old `remote_m1e:` section and its external component sources
   for `remote_m1e` and the patched `modbus`. Remove local additions whose only
   purpose was to operate the trials. The bundle already includes the hybrid,
   heartbeat, readbacks, shadow, timing, passive snapshot, maintenance, stack
   reservation and the installation's disabled unattended API/Wi-Fi restarts.
   Check the resolved configuration for the existing API disconnect override.
   Do not enable the upstream default-writing disconnect automation.
5. Compile the actual local YAML before installation, with no pending hardware
   command. After upgrade, verify the existing 108/109/128/552 readbacks,
   heartbeat, CCL/DCL, monitor and native mode. Check the actual names of the
   new HA actions. Remove the obsolete P2 and P3 observation templates from
   HA once no older receiver uses them. Retain the EMS Safety Heartbeat.
   An upgrade does not authorize or automatically activate any new control.

## Maintenance contract

- `ems_native_status` reads RAM and replies with `reason=NATIVE_STATUS`,
  decimal-string `boot` and `session`, boolean `restart_ready` and
  `restart_reason`. This is local readiness only. A status request performs
  no transaction. The pre-existing `ems_remote_commissioning_snapshot`
  stays available as a passive diagnostic, including observed register ages.
- Use only the secured EMS maintenance path for `ems_native_restart` with
  `expected_boot` and `expected_session` from the same boot. These IDs
  correlate the request and do not authenticate it. Restrict access to the
  encrypted API and HA actions. The EMS owns exclusivity, operator consent,
  JK, P1, EV, UPS and pending-action checks. ESPHome cannot infer EMS ownership
  or independent pack telemetry from Modbus.
- The ESP checks the heartbeat, readback ages, positive limits and grid relay.
  One accepted maintenance request per boot can queue one FC03 for 1100.
  A nonzero value, bus error, intervening write, mismatched response,
  loss of current evidence or missing HA subscriber prevents the reboot.
  The original 10 s bound applies only to finishing the explicit maintenance
  read and finding an idle bus. It never schedules a power change.
  There is no automatic replay. Verify a new boot and healthy observations
  before resuming. Investigate an unconfirmed restart independently.
- The passive monitor observes parser associations. An electrically ambiguous
  same-shape late frame cannot be ruled out. A mode word alone cannot prove
  physical safety. The existing [local fallback](EMS_LOCAL_FALLBACK_SHADOW.md)
  remains diagnostic only and never writes limits. Independent protection,
  a verified stop and an on-site rollback remain essential.

## Verification

Run the host checks in this directory with Python 3 and g++,
`test_ems_local_fallback.py` and `test_ems_native_maintenance.py`.
The native CI job compiles the sanitized profile with the unmodified stack.
No test uploads firmware, communicates with an inverter or proves operation
under a real communications failure.

## Read-only Remote register freshness (#388)

The native package includes the independent, diagnostic-only Remote range reader. It works in native/TOU, 1100+, idle, and alarm states, also without a Remote control owner or an EMS heartbeat. It uses the existing stock Modbus hub and the existing parser-associated FC03 monitor. The Deye [register map pp. 41–42](https://download.axilogi.com/DEYE/Other/MODBUS_RTU.pdf#page=41) describes 19 Remote registers: 1100–1101, 1104–1115 and 1117–1121. The four isolated ranges are 1100–1101, 1104–1109, 1110–1115 and 1117–1121; undocumented 1102, 1103 and 1116 are not requested by the diagnostic reader. This preserves the known core read path if a later range is unsupported on the installed firmware. No write, no watchdog refresh, no owner/lease/control or safety-source updates. ESPHome stock [typed Modbus FC03](https://api-docs.esphome.io/classesphome_1_1modbus__client_1_1_read_registers_action) and the existing monitor are reused; no second master.

Each range is read at most once per 10 s by the diagnostic reader, and skipped if all its words were recently observed through normal control. The existing bus queue and queued/in-flight Remote commands and native maintenance have priority. Four extra reads per 10 s is the maximum diagnostic request rate (0.4/s; actual bus availability and firmware support determine freshness). No immediate retry on an error. A failed/unsupported response leaves earlier observations unchanged; missing registers are listed separately in `remote_registers_missing`, and `remote_registers` reports raw unsigned words, age_ms, request ID and diagnostic FRESH/STALE (30 s). Never use this cached monitor snapshot as a physical authorization, safety proof, or evidence that a command completed. A missing/stale diagnostic does not change control or add a new blocking condition. No new settings or HA actions. Use the existing HA `ems_remote_commissioning_snapshot` response to see all supported words. Firmware compile, synthetic scheduling/parser tests and real readback after an independently verified safe update are separate evidence; the documented range is not proof every address is implemented on this inverter.
