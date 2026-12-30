# P3 — watchdog readback after confirmed mode-on (30 December 2026)

Only the final FC03 1101 following matched 1100=1 is a read at zero.
It can use an observation still current at dispatch, even if its remaining
lifetime is shorter than the full response allowance. The ticket, policy,
transport, current pack/phase checks and wire checks still apply. During
the P2-first handover the receiver can wait for the missing companion with
no transmission, within the original mode and trial windows. No stale
sample grants a read. No new poll, retry after transmission or timer reset.

Every write still requires its original authorization. A positive 1109
requires fresh independent zero and total net demand after the watchdog
read, with the original full reserve. Maximum request 500 W total DC,
rounded down to 495 W when there is sufficient demand. The 300 s window,
stop path and independent TOU confirmation are unchanged. No production grant.

In the existing status/diagnostic export, inspect `activation_probe` for the
matched 1100=1 read and the separate 1101 result. These are historical
readbacks, never evidence of present mode, zero or discharge. For a stopped
trial use the latched `p3_stop_reason`, even if later samples qualify.
See [EMS #388](https://github.com/Genesisfm/ems/issues/388).

# Field follow-up: independent stop and 1 A effect tolerance

The 28 Dec EXPLICIT trial reached 1100=1 / 1101=60, but failed at 408368 ms with 2997 ms left in the entry ticket. The diagnostic BMS reading during this trial was -0.734/0 A (CAN 0 A), and Robert later showed -0.61/0 A. See [field record](https://github.com/Genesisfm/ems/issues/388#issuecomment-8166148348). The strict 0.5 A effect threshold and coupling of OFF to proof and entry ticket are removed. Admission thresholds and physical protection are unchanged.

The effect threshold is now inclusive 1 A per pack with the same independent report timestamp checks. EXPLICIT waits for this evidence for at most half the configured watchdog interval, capped at 30 s from the final activation read. Then it proceeds with a fresh correlated mode read and at most one typed OFF, with all current local safety, source, transport and owner checks. OFF permission ends one configured watchdog interval before the original passive endpoint (180 s from ARM on the current installation); entry remains 105 s, passive 240 s, independent stop 300 s. No generic write lease extension or refresh. No success is claimed when the effect is unproved; independently confirmed native recovery is a separate outcome. No OFF is sent if already native, no retries after ambiguous transmission. WATCHDOG path remains unchanged apart from measurement tolerance. Both independent HMI and post-HMI FC03 are required, including recovery without effect proof. No production authorization.

# P2 • Begeleide terugkeer naar TOU (28 december 2026)

Historisch voor ESP PR #24 samen met EMS PR #544. Het volledige draaiboek, de vaste installatieversies en de consolecode staan in de [overdracht van #388](https://github.com/Genesisfm/ems/issues/388). Alleen begeleid nulvermogen. Geen productieautorisatie. De oudere chronologische ontwerpnotities hieronder zijn historisch.

1. Hergebruik het goedgekeurde onafhankelijke stopplan en de bestaande veiligheidscontrole. Een poging per schone start, alleen na READY, normale TOU en actuele, stabiele metingen. Controleer alle bestaande eisen voor de betreffende installatie. Geen tweede schrijver, EV-laden, actieve laadsessie of openstaande eigenaar. Kies vooraf één beëindiging met de lokale Arm-knop. Deze keuze staat daarna vast. De knop zelf leest alleen 1100, 1105 en 1110. De EMS start één REMOTE_ZERO na die controle.
2. **EXPLICIT** (Arm Explicit Exit) bewaart binnen hetzelfde ticket uitsluitend de mogelijkheid tot één FC16 1100=0, na bevestigde activering, onafhankelijk gemeten nulstroom, actuele veiligheidscontrole en nieuwe FC03. Bij reeds native volgt geen FC16 en telt het resultaat alleen als herstel. Bij onzekere uitkomst volgt geen herhaling. Een ACK volstaat nooit. Na de ACK volgt een aparte FC03.
3. **WATCHDOG** (Arm) retireert bij de activerings-ACK alle schrijfbevoegdheid. Eerste gecombineerde FC03 na het nominale interval. Geen refresh en geen OFF. Geen vrijgave op basis van verstreken tijd. De registerkaart beschrijft 1101 als instelbaar in seconden. Het woord is geen bewezen zichtbare afteller. De twee waarden 60 rond 366181 en 426260 ms bewijzen geen timerstart, duur of resetoorzaak. Geen wijziging van de eerder werkende activeringsvolgorde.
4. Beide routes gebruiken hetzelfde kanaal. Bij 1100=1 volgt na minimaal 5 s alleen een nieuwe uitlezing. Bij 0 bewaart de ESP de eerste 0 en de laatste 1 en vernieuwt de meting na 20 s zolang HMI-bevestiging ontbreekt. Lees uitsluitend de statusactie. Controleer ook daadwerkelijk herstelde normale TOU en vermogensgedrag op de installatie. Druk dan eenmaal op EMS P2 Confirm Native TOU. Na de bevestiging is opnieuw een overeenkomende FC03 vereist. De EMS toetst de sessie, het verzoeknummer en de actualiteit. Laat de sessie volledig afronden. Een terugval of gewijzigde identiteit mag geen succes opleveren.
5. Ongewijzigde grenzen vanaf ARM zijn 30 s voor starten, 105 s voor het totale schrijfticket inclusief eventuele expliciete beëindiging en 240 s voor de observatie. De resterende 60 s tot de vooraf afgesproken totale 300 s zijn bestemd voor de onafhankelijke stop. Bewaak deze grenzen ook onafhankelijk. Stop eerder bij gevaar of onzekerheid. Cancel Local trekt alleen lokale toestemming in en schakelt de omvormer zelf niet uit. Geen herstart of herhaling bij onzekerheid. De preflight-reset is uitsluitend voor een volledig afgehandelde leesbatch vóór toestemming.
6. Registreer beide resultaten apart. Activering, nulvermogen en ongewijzigde TOU-instellingen bewijzen geen terugkeer. EXPLICIT bewijst geen zelfstandige uitvalbeveiliging. Ook WATCHDOG onder normaal leesverkeer bewijst niet wat er gebeurt bij communicatieverlies. Voor productie blijven onafhankelijk gecontroleerde uitvalvalidatie, de overige kwalificaties en afzonderlijke autorisatie vereist. Geen opzettelijke net-, BMS- of communicatie-uitval in deze proef.

---

# Historisch logboek tot en met PR #23 • geen actuele bedieningsinstructies

## P2 — zero-demand commissioning (issue #388)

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
The compact ESP status reports a completeness flag and source window; the separate read-only `ems_remote_p2_diagnostics` reports all 27 values/ages. Each response is measured before serialization and limited to 4096 bytes; oversized output produces an explicit rejection, never partial JSON;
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
  p2_observations.received=true, snapshot_complete_current=true and both
  hardware_control and authority_verified=false. Use ems_remote_p2_diagnostics
  for actual pack currents/P1/temperatures and source ages advancing correctly. If missing, inspect exact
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


### Coherent observation and fixed command lifetime (follow-up to #388)

The HA attribute is an atomic 27-row snapshot with its triggering heartbeat
token and original source timestamps. The separate watchdog heartbeat is
still mandatory independent liveness (15 s, two valid tokens) but does not
have to equal the latest packet's token. A fresh, accepted complete frame
is usable in every phase until its original 12 s packet or 30 s row ceiling.
A future-UTC candidate cannot extend it or prove effect; invalid or unsafe
candidate data vetoes qualification, as do missing/expired observations,
clock regression, actual bus faults and hard BMS/P1/native protections.
The status handover flag is informational; completeness describes the
accepted frame. After a successful single FC03 batch the preflight waits
within the original 10 s for all current native/BMS/P1/baseline conditions
and atomically arms, without another query or timeout renewal.

For nonphysical supervised zero in the earlier fixture, the ticket is capped
at 12 s from issuance. The physical P2a entry instead has one transaction
budget derived from the fixed passive endpoint (see below). The 30 s ARM
window is solely for prepare AND submit, not the execution of an already
accepted one-shot entry. Both paths remain independent of the remaining age
of one snapshot. Every actual queue and
pre-wire decision still requires current qualified source and sufficient
completion reserve; every response must meet current evidence, immutable
ticket/scope and exact correlation. A still valid but too short observation
can defer a never-sent step under the same ticket; only its exact terminal
on_not_sent callback can resume it. A sent/uncertain frame is never retried.
The same rule applies to the single passive FC03 query. No automatic exit,
watchdog refresh, positive command, extra physical writes or age extensions.
The native watchdog and 240 s passive bound remain unchanged. Actual JK
reports after raw read and independent native HMI verification remain
required; pending future data never proves either effect.

Host regression exercises the shipped packet decoder and exact driver in
both delivery orders, including prepare, entry, short reserve retirement,
and invalid-source no-further-transmission. Unit regressions cover the
shared source qualification in all admission/passive combinations, atomic
preflight and immutable ticket boundaries. Existing passive-watchdog,
negative and positive-lock tests remain. No physical inverter proof
or production/live authorization is implied; use a single supervised
commissioning after all CI and existing native-control recovery are green.

### Physical activation write boundary and safe preflight reset (28 December)

Field #388: actual mode 1 obtained and both packs independently near zero; the final FC03 was blocked in ENTRY 2,986 ms before the ticket deadline. This is consistent with the configured completion reserve, but the prior fault lacked exact reserve/source/policy values. Independent native HMI and scoped owner recovery confirmed; no autonomous watchdog success established.

Physical P2a now ends the write route at the exact final FC16 1100=1 ACK, not after its readback. The existing individual FC03 1100=1 and FC03 1101 valid countdown are required immediately afterwards with the same qualified current safety evidence and exact response correlation, under the earlier of the original passive bound and one candidate watchdog interval from activation ACK. No write permission, refresh, reissued lease or extra read count; the fixed expiry FC03 and independent zero/HMI evidence remain mandatory. A mismatch, true source or transport fault, or exhausted bound still locks. Final watchdog timer unchanged at 60 s; source ceilings, entry write deadline and policy unchanged. Host actual physical mapping tests retire the synthetic write-policy bound at the final FC16 ACK, verify both read-only queries and successful autonomous expiry fixture, and reject a zero countdown without further traffic.

Status p2_arm.readiness gives the current read-only gate and native cap values before ARM; a failed prerequisite does not consume a read-only batch. p2_arm.preflight_blocker preserves the last specific wait reason through timeout. The explicit local P2 Reset Preflight is allowed only with all three callbacks received, the failed batch inactive and initially native raw mode, no arm/session/ticket/accepted command or cancellation, clean transport and locked candidate. It clears only the read-only batch so the next explicit arm requests three newly correlated reads; cannot reset bus faults, incomplete/uncertain operations, owner state, watchdog, write authority, or a Remote trial. No automatic replay. First-fault status includes policy/source deadlines, completion reserve and on-wire flag. No hardware upload or physical success claimed.


### Whole-transaction budget (28 December 2026 field failure)

Field #388: entry FC03 1110 was never sent although source/policy were current and the bus was clean: 2,993 ms remained of the former 12 s ticket against the unchanged 3,000 ms transport reserve. The physical sequence contains nine ordered entry frames; actual normal shared-bus turnaround/queue delay is not the measured RTU response alone.

The existing immutable passive endpoint is 240 s from ARM. The zero-only physical entry ticket ends once, at that endpoint minus two watchdog intervals (activation readback and subsequent countdown), one configured frame completion and the existing 12 s observation window for native evidence. With 60 s watchdog and 3 s configured completion this gives 105 s from ARM for the entire entry. The separate 30 s ARM still gates both prepare and submit; all current BMS/P1/heartbeat/source checks, exact correlations, configured frame cutoff and 240 s passive / 300 s independent total stop window remain. No renewal, replay, timeout shortening, additional writes, or positive physical authority. Entry still ends at correlated final FC16 ACK; only existing three passive reads and independent proof follow. Mode-2 and SOC word are only read as previously. Host tests use actual isolated encrypted API + RTU with per-frame 1.35 s response delay, 600 ms turnaround, ongoing 5 s source reports, full activation and expiry, plus a missing-response test. The tests do not establish physical firmware watchdog semantics or field success.

Review: Deye MODBUS RTU register map (https://download.axilogi.com/DEYE/Other/MODBUS_RTU.pdf#page=41), Modbus serial line single in-flight request/configured response timeout (https://www.modbus.org/docs/Modbus_over_serial_line_V1.pdf), ESPHome turnaround and send-wait distinction (https://esphome.io/components/modbus/), HACS public remote-control implementation (https://github.com/mk-devs/deye-modbus-ha-mk), and Tweakers real-user report (https://gathering.tweakers.net/forum/list_messages/2177594/70). The forum reports staging watchdog/side/mode/setpoint then activation last; the HACS README suggests mode first, so these experiences do not prove identical device firmware behavior. We keep the previously verified installation-specific activation-last zero-only sequence and 60 s watchdog. No forum claim is a hardware safety release.

## Maintenance after a completed physical P2 session (#388)

Only the supervised package exposes `ems_remote_p2_restart` (two canonical
nonzero decimal strings `expected_boot`, `expected_session`, no response).
There is no general reset service or restart button. The EMS must first
verify its own durable owner is clear, the matching trial completed,
native TOU and actual power are normal, and the operator consents. The
receiver has no access to the EMS database. Local native API clients
retain access to this guarded action and must be trusted accordingly.

The receiver advertises `p2_arm.restart_supported` for discovery and
`p2_arm.restart_ready` for current local eligibility. Polling status while
the baseline settles does not consume an attempt. Eligibility is checked
again at delivery and before reboot. The EMS must still verify ownership,
consent and session. A successful request for the same completed session
permits a single FC03/1100. Prior
raw 0, old identity, a lost callback, a busy or cancelled session, or an
ambiguous reply cannot trigger a restart. The terminal proof requires
zero evidence, operator TOU confirmation, a subsequent native response and
the exact accepted session. Explicit exit also requires sent and acknowledged
OFF. Existing pack/P1 baseline, heartbeat, limits, relay and transport
checks apply throughout the restart check. A new conflicting observation,
intervening non-read request or timeout invalidates the probe. No retries,
no inverter writes and no reset of a fault. `p2_arm.restart_reason` reports
a refusal or the requested read. Missing API replies are not confirmation.
Verify a changed ESP boot, clean locked state and normal installation
before any new supervised action. This maintenance restart is never proof
of fallback during interruption of an active session.


## P3 500 W: isolated transport test and field handoff

The accepted EXPLICIT and WATCHDOG zero tests on 29 December 2026 remain
valid for their scope. No repetition is needed for this test-only change.
The positive candidate is exercised on the existing encrypted Native API
and PTY, using a fixture DC budget of 500 W, a fictitious 50 V floor and a
10 A ceiling. At the candidate scale (15 W/LSB) the staged zero is followed
by one charge word for 495 W, verified by FC03. The synthetic source, AC
budget, SOC and measured-effect events are fixture inputs. The separate
cases exercise normal revoke, accelerated stop deadline, loss of qualified
evidence and absence of an ACK for the positive write. Count actual RTU
frames; no automatic renewal or repeated positive write. Loss and unknown
write outcome must remain locked, without a claim of native return. The
accelerated expiry of authority is not a measured five-minute stop bound.

On the real 15K, mode 2 was used only for zero; the candidate mode 5 scale,
charge direction, SOC stop and local limiting behavior are still unproven.
The existing ESP32 receiver must continue to reject positive commands.
The proposed supervised trial is 500 W maximum, including a 300 s total
window for entry, measurement, explicit stop and independent confirmation.
The reported 120 A hardware limit is separate from the requested 500 W
software limit. See Genesisfm/ems#388, comments 8105081632, 8196910376,
8197329058 and 8197915179. No ESP upload or EMS update is necessary for
this host-only test. Real power admission and full-loss qualification
remain separate work using the existing ownership and physical stop
mechanisms; do not activate the dummy profile on the real device.


### Owner decision: discharge is the first nonzero field trial

29 December 2026: Robert requests discharge first, with the existing
charge limit retained as protection against an unintended reversal.
A separate discharge candidate type implements the provisional sign/scale
and the 500 W ceiling in the protocol arithmetic. It uses DCL, native
discharge cap, qualified DC-equivalent sink budget, voltage bound and
SOC above the reserve. It is intentionally not accepted by the existing
charge-only Driver and cannot be passed through its charge envelope.
The first field test must measure the actual direction and DC magnitude
without defeating the existing anti-export or reserve protections. Charge
limits are not a discharge-power ceiling. The charge PTY regression
remains useful for unintended-direction and existing candidate behavior.
No physical discharge trial is enabled by this PR.

The shared Sequence now also has a candidate-only discharge entry: keep mode 2
and the existing SOC word, prove zero before queuing the candidate discharge
word, no renewal, explicit mode-off followed by native observation, one use.
The calls are exercised by the pure C++ regression only. The physical Driver
does not call this new method or accept the DischargeCandidate type. Mode 2
nonzero behavior and actual reserve enforcement are still unproven.

### P3 admission and maintenance — 29 December 2026

P2 retains its own 15 A/pack and 10 A/phase commissioning checks. For P3
only, require two distinct fresh reports without a fixed current delta, reject charging above +0.5 A per
pack and compare summed discharging currents without cancellation to the
lowest of DCL, 109 and the 120 A installation ceiling. All hard pack,
reserve, relay, P1 and owner checks still apply.

Before a zero transfer, use existing local 627–635 readings (max age
12 s, publish spread <=2 s) in P1 order L1/L2/L3 = Deye L1/L3/L2.
Estimate each phase as P1 current plus max(abs(output current),
abs(output W)/output V). Require <=22 A on each. Check the displayed
output readings and wiring against the installation before using the
supervised trial. This snapshot cannot bound changing loads, prove phase
allocation of a new setpoint, or substitute for independent protection.
No new periodic Modbus poll. If entry is cancelled before any activation write is sent, retire the staging sequence and verify native mode with a read-only 1100=0 check. Missing observations may wait only inside the original entry deadline before activation; no new entry frame is sent without evidence. Confirm that sensors represent the
inverter branch and that the observed AC transfer is plausible.

At zero use total net P1 demand (the smaller of total import and sum
of phase imports, minus measured total export) less absolute measured DC
residual. Install the P3 v2 observation package with both total-power
sensors; do not infer export from clipped phase imports. When insufficient,
allow up to 12 s from the first such zero for newer reports on the three
phases and both total-power sensors within existing deadlines. Individual
phase export may occur; no assumption of balanced allocation or CT export
limiting in Remote Mode. Retain all per-phase current and transfer limits. No
positive write on a repeated sample, no lease refresh. Stop on failure,
expiry, cancellation or effect as before. 500 W is the request ceiling
(495 W candidate at most), not a physical guarantee. No production grant.

After a confirmed native return in the same P3 session, including a
controlled abort without discharge, the existing explicit maintenance
action may perform one fresh correlated 1100=0 check and reboot the ESP.
An owner, active trial, unknown outcome, fault, contradictory read or
uncertain stop must not be cleared by restarting. Never retry a request
of unknown delivery. This is not a communication-loss qualification.

### ESP32-S3 status stack

The captured previous-boot trace ends at FreeRTOS
`vApplicationStackOverflowHook` on core 1. It does not identify a task or
application caller. The supervised package reserves 12 KiB for the ESPHome
loop task. Status rendering reuses one receiver-owned, freshly filled
window. Control decisions continue to use their own snapshots. The candidate
build checks both non-inlined Xtensa frames independently against 2 KiB.
This is a regression check, not a bound on the whole call chain.

After updating, first observe without arming. Compare boot ID and increasing
receiver time across repeated status, P3 and diagnostics requests. Record
`loop_stack_configured` and `task_stack_low_water` in the detailed P2
response. The latter is the minimum unused stack reported by FreeRTOS on
the calling task since startup. A new boot, missing response or new crash
requires investigation before any trial. Never use a reboot to clear an
unresolved trial or as a substitute for confirming native control.
