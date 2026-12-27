# P2 — zero-demand commissioning (issue #388)

P0/P1 complete on SUN-15K-SG05LP3-EU-SM2 MAIN 2107-1175-1809 / HMI
1001-C05C, protocol 0104. Installed read-only ESP head 0075a978...
P1 1643/1643 parser-associated transactions, 104 ms observed maximum,
eight register IDs unchanged across 69.171 s. Do not repeat P1.

The existing M3b production candidate used a positive power plan: following
the zero observation it would issue the charge request. P2 adds a separate
zero-demand branch within the same actual sequence implementation, retaining
the staged entry/FC03 checks. It holds without a positive command, permits
one explicit refresh only, and distinguishes explicit exit from independently
observed expiry. Existing positive encoder and production branch unchanged.
No API caller/provider is currently authorized for this new sequence; there
is no upload or physical activation from this PR. No new Modbus polling.

## What must be established before the first physical trial

1. An appropriately qualified installer identifies the existing means of
   safely terminating the trial independently of ESP / RS485 / HA /
   candidate watchdog. Confirm suitability for actual inverter, parallel
   battery and grid installation, including unexpected power transfer.
   Record the approved method, device and accessible controls. Do not use
   deliberate BMS trips, main fuse overload, or improvised DC disconnection.
2. Qualified review establishes an independently bounded test arrangement
   and validates its stop method without experimenting on a loaded house.
   Existing physical protection and existing BMS/temperature/P1 limits stay
   in service; no reduction of the 30% reserve. Identify existing writers and
   confirm exclusive access to candidate remote path.
3. Pick one normal quiet native window (no EV, manual/100%/economic charge
   owner, uncontrolled PV or AC-coupled generation, pending restore).
   Confirm fresh per-pack and P1 measurements and native baseline. An actual
   independently qualified local commissioning provider is still needed.
   No always-true flag, generic HA raw write button, or assumption based on
   the 104 ms maximum. Use exact firmware and approved bounded watchdog /
   physical-stop budget from the qualified procedure.

## Test record (two distinct runs, not a production charging session)

| Run | Evidence required | Accept / stop |
|---|---|---|
| P2a: zero-demand entry and autonomous expiry | Baseline; timestamps of staged requests, ACK and reads; physical JK currents, P1 and inverter native/remote indication; actual watchdog countdown while normal reads continue, no renewal; physical mode and native response after expiry | Zero commanded transfer only; normal reads do not refresh timer; actual native return independently confirmed within qualified bound. If unexpected transfer, lost evidence or mode ambiguity, terminate by approved independent means; no replay. |
| P2b: one refresh and explicit exit | Only after P2a passes; separately authorized new trial, same fresh admission. Record countdown before/after one refresh, explicit exit, independent mode and physical response | Exactly one intentional refresh, no positive power command, confirmed independent native return. No automatic retry or positive legacy takeover on uncertain ACK. |

The approved independent stop must remain available throughout. No deliberate
net outage or loss of ESP/RS485 during P2; those are P4 tests in a suitable
qualified controlled arrangement. No forced BMS trip. Actual stop/expiry
budget, firmware behavior and physical effect cannot be inferred from host
tests, register readback, or timestamps alone. If exact behavior is not
established, remain in native A and do not proceed to P3.

This is a commissioning design and candidate sequencer regression, not
physical permission. Missing input: actual qualified stop arrangement and
trusted local provider. Manufacturer/community data from M3a remain candidate
evidence; exact 15K autonomous return is not confirmed. Same existing owner
journal must be used before any future physical write. No second regulator
or additional safety thresholds. Prior #388 M3a and P0–P4 plan take precedence.

## P2 local observation bridge (27 December 2026)

Previous driver CI (52086834258) passed host and ESP32 compile. Robert
reported the installer approved the independent stop arrangement (#388).
This does not validate candidate firmware behavior. The most recent EMS
diagnostic export at 10:15 CET reports native TOU_DISCHARGE ownership;
it is NOT a current test-window authorization.

The existing FastSafetyMonitor heartbeat is the trigger for a single HA
template packet, not a second poll. The 27 fields use the confirmed IDs
in EMS battery_safety_shadow.mapped_roles()/diagnostics() and grid_safety.P1
(BMS currents, temperatures, cell limits/readings, alarms, MOS states,
frame age/connectivity, all three P1 currents). No remapping of existing
sensors. The source is independent of the Deye RS485 bus, but NOT independent
of HA/EMS/Wi-Fi. ESP stores original HA last_reported, source frame ages,
token, capture time and monotonic receive time. A repeated token or old
capture cannot renew the observation. The existing diagnostic limits (12 s
packet, 30 s numerical/frame ages) only determine observation availability;
they are NOT a safe physical watchdog or reaction budget. Binary values are
observations alongside the corresponding fresh frame, not separate heartbeats.
The ESP status reports all values/ages and a separate completeness flag;
no authority, driver provider, or positive write is installed.

Installation preparation (read-only):
- After green CI, add home_assistant_p2_observation.yaml to the existing HA
  packages (or merge its template block); confirm sensor.ems_p2_observation
  exists and its packet attribute starts P2:. Existing heartbeat unchanged.
- Pin ESP repository to the reviewed commit and add optional
  ems_p2_observation.yaml alongside existing remote API package. Keep
  compile_candidate off on the actual device; do not install patched
  firmware or start a physical trial merely because the status is complete.
- Call existing ems_remote_status twice on successive heartbeats. Require
  p2_observations.received=true, snapshot_complete_current=true, actual
  pack currents/P1/temperatures, source ages advancing correctly, and both
  hardware_control and authority_verified=false. If missing, inspect exact
  source role and source report timestamp; do not invent values or extend age.
  Compare current values against HA independently. No forced outages.

Single remaining commissioning integration: bind these observations and the
existing EMS owner journal/approved local stop budget to the existing Driver
provider, explicitly separate zero-trial authorization from positive profile
verification, and qualify receiver correlation/physical timing on the exact
patched build. Do not equate packet completeness with admission, a healthy
heartbeat with fresh CAN, or native raw register zero with verified native
authority. Record the installer-approved maximum trial duration/independent
stop procedure before any write. P2a/P2b steps above then apply with the
operator and installer present; collect timestamps, owner, raw readbacks,
both packs and all P1 phases. P3 remains prohibited until native return is
demonstrated independently. No additional polling unless the test procedure
requires explicitly bounded diagnostic reads.

## Source-to-provider and zero-owner contract (field follow-up)

Actual read-only operation: 46/46 consecutive packets accepted over 230 s,
then expected WAITING_FOR_CLOCK at the next heartbeat; no new authority
while pending. `Receiver::source_window` / `Runtime::p2_source_window`
provide typed original frame identity, values, computed ages and a
receiver-monotone source-freshness ceiling. No JSON/status round-trip or
poll, no new age thresholds. A newer pending/rejected frame, stale row,
heartbeat mismatch or regressed clock excludes new source admission.
The ceiling cannot replace a policy, safe-stop, physical reaction or
watchdog budget; a previously issued deadline must never be extended by
reading a later window. Binary states are tied to the independently fresh
frame ages, not their last change timestamp alone.

The EMS zero-only owner uses the existing M5 journal and immutable native
ticket; no second DB or regular-cycle dispatch. On a real installation
neither a source window nor the zero owner record installs a trusted
provider. Still required: qualified stop duration/procedure, actual
scope/owner handoff and revision/transport correlation, typed local native
baseline and independent zero/native physical observations. Existing M5
recovery must not silently end an explicitly bounded P2a observation by
sending an automatic exit: current M5 recovery is unchanged and no live P2
caller is connected. Keep negative recovery and hard-stop ownership fences
on uncertainty; do not extend stale authority to avoid the clock wait.
No physical write route or upload in this change.

## Autonomous expiry result

A qualified P2a provider must supply a separate bounded passive observation
window at zero submission. After verified zero effect, the driver retires
its write authority and enters EXPIRY_OBSERVATION. No refresh, automatic
mode-off or positive command can follow. A fresh request-correlated raw
native-mode observation and independently qualified autonomous physical TOU
return, both after the last entry read, are required within the original
and current passive bounds. A raw zero, elapsed watchdog time or unrelated
physical event cannot complete the trial. A missing result or invalid safety
evidence ends in FAULT_LOCKED. A proven result ends in EXPIRY_OBSERVED (normal
commissioning completion). This terminal state does not clear the durable
EMS owner record or grant another command; those remain separate work.
The host synthetic provider tests success, raw-only and foreign evidence.
The real provider remains absent and no physical behaviour is asserted.
P2b continues to use the existing single-refresh/explicit-exit path.

## Native zero-only provider boundary

The candidate runtime now accepts an internal C++ qualified provider only
before setup. It obtains original typed JK/P1 source evidence itself,
passes it to the qualified local provider and clamps the returned evidence
freshness to that source window; no window means no authority. The receiver
can issue a zero ticket only for the local provider scope and initial
verified native baseline; submit must match an already-bound durable
owner request. Client JSON cannot fill provider fields; nonzero actions
remain rejected on ESP32. The accepted receipt is available to the existing
owner recovery, while status never equates the receipt with physical proof.
There is no YAML or HA action for installing the provider. The shipped
candidate compile still has no qualified provider instance or real
installation-specific budget, and the EMS client still admits dummy only.
This change establishes the receiver integration boundary; it is not an
installation or permission to write. A subsequent qualified local provider
must actually consume the source frame and existing native/owner evidence,
and cover the complete transfer/independent stop budget.

## Agreed total P2a ceiling and EMS recovery handoff

Robert confirmed a maximum total trial of 300 s and installer approval of
an independent stop procedure in #388. This is not a watchdog-register
setting. The installer/provider must choose an earlier absolute passive
endpoint reserving sufficient time to stop independently. The driver
rejects a nonzero passive endpoint at/past submission or 300 s or more
in the future, exposes its captured immutable receiver deadline for exact
owner recovery, and never renews it. The EMS's matching process-local
monotonic grant is lost on restart; the ordinary recovery path remains
active on any stop, missing/mismatched observation or elapsed grant.
No device-specific watchdog duration is chosen here. No actual provider
or physical trial admission is implied by these two bounds.

## Supervised physical candidate (not production authorization)

The explicit `ems_p2_supervised_zero.yaml` package now supplies the actual ESP32 provider, using current JK/P1 source windows, the existing watchdog/cap sensors and parser-associated native readbacks. After independent HMI normal TOU and a stable supervised baseline, press the existing Arm button once. It requests exactly three one-shot FC03 reads (1100, 1105, 1110), requires this batch's callbacks and new matching monitor observations within 10 s, then checks mode 0, power strategy 2 and the existing SOC word before arming. No polling, retry, or writes from the button. A cancelled, timed-out or completed batch is not reusable during this boot; status includes the preflight mask and sticky prepare reason. Local arm expires after 30 s, the observation window is 240 s from arm, leaving 60 s of the agreed total 300 s for the independent stop. One trial per boot, no refresh, no positive power, no persistent policy change. The real cutoff is the configured RTU response timeout; it is **not** a proved physical complete-response horizon. A clean boot/zero fault epoch is required. After the final raw entry read all write authority is retired; capture both fresh independent JK zero-current reports (0.5 A inclusive test criterion) and one fixed readback after the candidate 60 s watchdog delay. Confirm normal TOU separately on the HMI and then use the explicit confirmation button. The status flags for qualified production authority remain false. If any step fails or is ambiguous, do not repeat or refresh; use the agreed independent stop/review, not an automatic mode-off write. The physical test preserves existing mode-2 and 1110 instead of writing mode-5 or changing the SOC. Firmware-specific behavior and RAM storage are unproven.

### Approved stable discharge baseline (27 December 2026)
Native baseline need not already be zero. Robert and installer approved at most 15 A discharge per pack (near-zero tolerance up to +0.5 A; no charging above it) and at most 10 A per P1 phase at admission. Require two independently reported current samples per pack within the existing 30 s freshness ceiling, with <=2 A variation per pack, solely as a repeatability criterion. No additional polling. Recheck bounds until raw activation is observed. Independent post-entry zero observation remains +/-0.5 A per pack; all existing BMS/native/P1 hard limits, zero-only command, no refresh, watchdog, deadline and HMI return checks unchanged. No production authorization.

### Aborted preflight/entry, 27 December 2026

The first accepted on-installation P2 command was followed by `FAULT_LOCKED/CANCELLED`; the HMI and a new FC03 1100=0 later confirmed normal TOU, but there was no verified zero effect or expiry. The exact initiating cause was not retained. The EMS fault timestamp was close to the short immutable entry-ticket deadline; this is correlation, not proof of cause. The driver now retains the first fault reason, phase, register, receiver time, original ticket deadline and provider reason through a later local revoke. A completed/in-flight P2 entry transaction no longer has to reserve a second full completion interval; every new queue and pre-wire decision still requires the original completion bound, and every response still needs a current source, exact scope and unchanged absolute deadlines. No watchdog, age, native safety limits or physical acceptance criteria changed. Do not retry P2 before CI and existing native-control recovery are verified.


### Bounded entry source handover (follow-up to #388)

The HA attribute and independent heartbeat arrive separately, even though
the packet embeds the trigger token. Strict current-token selection is
unchanged for admission and every actual queue/pre-wire decision. During an
already accepted zero-only ENTRY, a complete previous observation can
temporarily support waiting and accounting for an already transmitted
correlated response only; it retains its original age and absolute source
bound. No current source means no new frame. A pre-wire denial during a
qualified handover may continue the exact unsent step only after the hub's
matching terminal `on_not_sent` callback, never after a sent/uncertain request.
No new lease, watchdog refresh, additional write, or automatic exit. No
change to normal/positive paths, HA mapping, or hard native/BMS/P1 limits.
Rejected, invalid, stale or regressed sources and an elapsed immutable ticket
remain fail-closed. A new pending packet is screened for invalid samples and
hard pack/P1/baseline conditions; it cannot grant authority until current.
The host native API dummy RTU scenario uses the actual HA packet decoder,
source selector and entry driver in both publication orders, not a physical
inverter or verified physical effect. Source-only negative tests retain the
original clock/age/replay limits. No hardware upload or field authorization.

A separate host-only deterministic interleaving changes the token after a
frame was queued but before its pre-wire check. The real hub must deny
transmission and report the exact unsent terminal before the same step can
continue on a new current packet; the PTY must see no frame during the gap.
The status completeness flag uses the same strict source selector.
