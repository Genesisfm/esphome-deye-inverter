# Passive Modbus monitoring on the existing installation

This branch is based directly on the installation pin
`5a8376df5aaf12c38eb94bc76a2549329ae3f409` and contains no experimental
remote-control driver, bench guard or Remote Mode action. The monitor file is
identical to the one tested in M1d [run 52012160696](https://github.com/Genesisfm/esphome-deye-inverter/actions/runs/52012160696)
(11 frames, 7 parser-associated responses, 4 without paired response, zero
additional frames; full dummy ESP32 build success). Stock ESPHome 2026.12.2
is used unmodified. CI compiles a sanitized representative config based on the
user's shared ESPHome YAML, not the current complete live YAML: later manual
read-only diagnostic additions are not available in GitHub and must be kept
unchanged.

## Installation after CI and owner's explicit update approval

1. Preserve/export the full existing ESPHome config and current firmware
   rollback path. Do not edit secrets, local diagnostic buttons, limits,
   reboot settings, native automation or the existing four package files.
2. Change only `packages.pv_inverter.ref` from the exact installation pin to
   the exact reviewed, CI-green commit on this branch. Add this single line
   under the existing `files` list:
   `- pv_inverter/optional/ems_modbus_timing_monitor.yaml`.
3. Validate and compile the actual YAML in ESPHome before upload. If
   validation, flash headroom, or compile fails, revert both YAML changes.
   Update at an agreed quiet moment with native Deye regulation unchanged.
   No Remote Mode action enabled, no new inverter writes from the monitor.
4. After ESP reconnect, the two diagnostic text sensors should appear:
   **EMS Modbus Timing**, **EMS Modbus Native Cap Read Age**. Allow 60 s,
   capture both states with time and existing relevant Modbus warnings.
   Check standard readings, current regulation and existing safety status.
   Roll back the package change if normal communication degrades.
5. Collect during ordinary operation for a representative interval including
   normal quarter transitions and loading (no intentional faults or extra
   polls). Compare counters between snapshots (reset on restart); log the
   maximum and histogram buckets together with sample count, unresolved
   requests and relevant logs. Do not interpret absence of errors as proof of
   a hard response bound, or adjust watchdog/lease/safety timeouts automatically.

The monitor publishes locally once a minute, using existing ESPHome
modbus_monitor callbacks. No polling, write, flash persistence or changes to
send-wait/turnaround. p95/p99 are rounded-up buckets in ms (5001 means >5000ms;
0 with no samples is no data). `pair` includes parser-associated exceptions
and potentially canceled shells; an equally shaped late response can still
be associated incorrectly. `unpaired` is observed on next transmit, not an
independent timeout counter. Native cap ages are associated FC03 replies,
not authoritative BMS/temperature/P1 freshness. Queue latency, unseen late
frames and true maximum timing require separate evidence. Diagnostic-only,
no Remote Mode authorization.

Rollback: restore pin and remove only monitor package line; preserve current
manual readbacks and other user customizations. No production release or
upload is performed by this branch.
