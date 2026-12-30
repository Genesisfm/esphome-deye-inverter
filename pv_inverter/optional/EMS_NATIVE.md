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
