# #388 — commissioning preparation, read-only release

This branch is based on the standalone native monitoring PR #9 (base head
6a31ed0c8819dd183e7320fa46cce6b77326b773). It reuses the exact passive monitor
from green M5 #13; the new HA action only returns existing observations.
No experimental driver, prepare/submit/revoke, external component, patched
ESPHome, timed write, extra Modbus poll, or new limits. Stock ESPHome 2026.12.2.
M5's actual positive production path is not yet available.

## P0: one compile-only preparation

- Save the full current ESPHome YAML and previous ref; preserve local manual
  read buttons, secrets and all existing packages/settings. Verify current
  ref/files are based on #9 or the previously verified installation pin;
  if different, compare before changing. Update only the ref to the reviewed
  CI-green head of this branch and add
  `pv_inverter/optional/ems_remote_commissioning_snapshot.yaml` once.
  The existing timing monitor remains included exactly once.
- Compile actual YAML without upload; representative CI is not proof of
  Robert's later local customisations. Confirm no action with write semantics.
- Separate approval and quiet native window before any ESP upload: no active
  EMS grid-charge owner or pending restore, native settings confirmed, no
  battery/session transition. No EMS update needed for this read-only step.
  Rollback by retaining the exact original YAML/ref; no inverter register
  restore action from this package.

## P1: one grouped snapshot (no writing tests)

Once the read-only version is installed with separate approval, keep native A.
In Home Assistant Developer Tools → Actions use the device's actual action
`esphome.deye_modbus_communicatie_ems_remote_commissioning_snapshot` (search
for the suffix if the HA entity prefix differs). No parameters. Copy response
with local time, not credentials. Run existing manual read-only buttons
once for the eight known registers if they are missing from the response.
Capture the action response and one immediate second response. This verifies
the new source wiring, not repeat the already successful eight reads.

Accept: schema=1, hardware_control=false, live_authorized=false,
independent_local_authority_verified=false; all eight raw words from actual
reads with ages and associated_request. No observation ID regenerated just
because the HA action ran; unrelated normal polls may advance bus.tx.
Compare existing native cap/relay ages, CCL/DCL, ESP diagnostics and existing
EMS/HA values (both JK packs and P1 phases). After the next ordinary
quarter transition, obtain one existing diagnostic export. A difference from
the Dec 26 baseline is an observation to explain, not a reason to write an
old value back. No fresh independent mode proof from parser association.

## P2–P4: test acceptance plan for separately authorized qualified commissioning

No write commands are included here. Do not run physical Remote tests using
the current locked firmware. Before P2, an appropriately qualified person
must approve the exact test setup, existing independent hard bounds and
independent means to terminate testing if software/communication fails.
Use previously agreed M3a scope: no EV, top-charge, manual conflict or
uncontrolled PV/AC coupled production. Existing limits, per-pack checks and
reserve remain in effect. If a necessary protection cannot be independently
bounded, do not proceed on the live house installation.

| Block | Measurement / acceptance | Failure |
|---|---|---|
| P2 register/exit/expiry | Exact firmware/profile, staging and activation with no commanded energy transfer, actual watchdog behavior and independent native return/physical response; record TX/ACK/readback and independent timing. Normal reads must not refresh timer. | No further activation if semantics, exit or timeout uncertain. No guessed values or replay. |
| P3 limited charge | Only after P2 passes. Independent JK currents/temperatures/SOC on both packs, P1 L1/L2/L3, Deye and HA diagnostics. Verify charge direction/scale, actual cap/goal, SOC stop and existing native/UPS/export boundaries without deliberately forcing trips or overload. | Stop on mismatch, unexpected power direction or limit violation, unverified native state. |
| P4 autonomous recovery | Controlled test arrangement rather than disconnecting communications or mains from a loaded home; verify loss of EMS/HA/ESP/RS485, no stale replay/positive legacy takeover, independent native state/expiry, reserve/UPS. Verify actual safe restore before accepting new owner. | Unknown mode/ACK-only recovery is NO-GO. |

One record per block: exact version/ref/firmware, time, commanded state,
actual register response, observed physical mode, both pack values, P1 per
phase, configured bounds, actual response time, pass/fail and return
condition. Existing #388 M3a/F9 evidence and CI are primary references.
No new limits or test-induced bypass of BMS, export, UPS or P1 protection.
No inference of RAM storage from readable registers; count write deltas after
qualified normal use. Physical GO and actual positive admission/release
implementation are separate from CI. No Deye-support waiting requirement
for this read-only stage; no claim that support/third-party reports prove
the actual 15K firmware.

## Scope of current release

P0/P1 only. P2–P4 acceptance criteria are prepared, not executed or authorized.
No flash, merge, or live changes performed in this work.
