# M1c — late-response/drain contract, conditional host experiment (#388)

## Decision (26-12-2026)

Keep variant B1 (economic net charge only). Do not rely on an RTU response
timeout, CRC, a local sequence, UART flush, or t3.5 silence as proof of
correlation. M1b reproduced late FC03/FC16 responses accepted by ESPHome
2026.12.2 as newer responses (owner evidence:
https://github.com/Genesisfm/ems/issues/388#issuecomment-8103229069).
A device/PDU-specific pre-wire grant fixes stale outgoing commands, not that
incoming ambiguity. No existing evidence identifies this as the cause of the
historical EMS verification incidents; this is a concrete possible mechanism.

Targeted sources: [Modbus application specification V1.1b3](https://www.modbus.org/file/secure/modbusprotocolspecification.pdf),
[serial line specification](https://www.modbus.org/docs/Modbus_over_serial_line_V1.pdf),
[libmodbus response timeout](https://libmodbus.org/reference/modbus_set_response_timeout/),
[byte timeout](https://libmodbus.org/reference/modbus_set_byte_timeout/);
[exact ESPHome parser/wait/source](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/modbus/modbus.cpp),
[device callbacks](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/modbus_controller/modbus_controller.cpp).
The standards describe normal responses and a master timeout, not a hard
Deye firmware-specific latest-response guarantee. Targeted searches for our
SUN-15K-SG05LP3-EU-SM2 MAIN 2107-1175-1809/HMI 1001-C05C did not find one.
Forum reports of timeouts are not bounds. No support response dependency for
development; lack of evidence is not permission to invent one.

### Compared alternatives

| Option | Verdict |
|---|---|
| Longer fixed timeout, flush, sleep, double read, sequence IDs | Rejected as standalone: cannot exclude future identical late frames; flush discards only already-buffered bytes, repeated reads can share same stale shape. |
| Strict response matching alone | Useful defense against distinguishable mismatches, not same-shape ambiguity. Read response byte count does not echo register start; FC06 echoes address + value, FC16 start + quantity but not value. Exception is negative, not confirmation. |
| Track unresolved response signatures forever; skip only overlapping requests | Without a proven expiry indefinitely blocks same-shape native reads/writes; higher queue complexity and cannot rule out physical collision even with a disjoint response. Rejected for B1 on this shared bus. |
| Separate FC/address/count or FC06 instead of FC16; FC23 / TCP transaction ID | Can reduce collisions, not guaranteed (same read count, same repeated setpoint/ACK, exceptions, gateway can still misassociate underlying serial replies). Not a substitute; unsupported protocols/register maps not adopted. |
| **Single shared bounded drain + strict match + local revoke** | Chosen conditional candidate. One outstanding request, ordinary native queue unchanged outside bounded fault window, no extra polling, no added Deye writes. Requires provable completion bound covering ALL relevant shared-bus traffic, not only Remote. |

### Why a bound is necessary
A valid late FC03 result for register X and a genuine new FC03 result for Y
with equal register count have identical on-wire grammar and may even have
identical values. Likewise FC16 ACK of X/N with old/new value. Two histories
can produce identical bytes and timing after a new TX; no algorithm using
only those bytes can distinguish them. A receiver-time app ticket identifies
an intention, not a response on this bus. Changing timing or comparing
several such reads cannot guarantee recognition of an arbitrary late reply.
This is also true if a slave repeats a previously successful response.

## Contract for eventual production implementation (not implemented live)

1. Existing hub `modbus_1`, slave 0x01, single writer/scheduler. Use M1a exact
   pre-wire gate. The source-pinned package sets 9600 baud, stop_bits 1,
   70 ms turnaround, 5 s nominal update_interval and offline_skip_updates 3
   ([init.yaml pin](https://github.com/Genesisfm/esphome-deye-inverter/blob/5a8376df5aaf12c38eb94bc76a2549329ae3f409/pv_inverter/packages/init.yaml)).
   Current source default send_wait_time is 2 s (start/driver wait, not
   full-completion bound); build/runtime settings still need identity check.
   At 9600 8N1 an eight-byte frame needs ~8.33 ms on wire; 256 bytes ~266.67 ms,
   excluding turnaround, target processing, driver RX visibility, scheduling,
   partial/malformed frames and uncertainty. These are lower-bound examples,
   NEVER an inferred safe Deye timeout. No new polling or normal writes.
2. Measured/proven local contract: define H = conservative upper time of
   request's last on-wire bit + evidenced max time to last response bit +
   worst RX visibility/parse/scheduler delay + uncertainty. Use receiver
   monotonic 64-bit time, conservative rounding and bounded arithmetic,
   never UTC and never a fresh TTL after a timeout. Evidence for the complete
   frame, not just first byte. Scope includes all permitted legacy and B1
   functions/lengths and all naturally allowed load/temp/firmware modes,
   initialization/reboot and direct UART path. Reject unsupported/custom
   or broadcast request types at B1 admission unless separately proven.
   Bench horizon starts just after send_frame_ plus conservative remaining
   TX offset; actual physical TX completion/ISR/driver time still to verify.
3. **Normal:** only CRC-valid matching address/FC and exact response shape
   can be delivered. FC03/04 verify byte count/length; FC06 compare echo
   address/value; FC16 compare address/count (not written value).
   Exception = error, never ACK. Check H also at the actual parser before
   callback. A valid frame is not proof of correct value/effect. Success
   may release immediately ONLY if one-response-per-request (no delayed
   duplicate, no extra writer/bridge) is demonstrated for path. Otherwise
   retain the full H horizon after every success too, or prove an alternative.
   Test availability before choosing that slower option; neither assumption
   is supplied by the owner. Never install a blanket slow poll policy.
4. **Timeout, mismatch, interruption while waiting, silent cancel in-flight**:
   immediately invalidate the guarded B1 session and revoke positive grants
   across *all* bus clients, not just the remote device; prevent future B1
   refresh and cancel its own queue. Distinguish cancellation before TX (no
   new unresolved response) vs after TX (irreversible). Hold transmissions
   on this one bus until H, process/discard any old frames while no new
   transaction exists; no early release on first late frame and no renewed
   deadline after late bytes. Existing UART RX/buffer/turnaround/idle checks
   must additionally be clear; never blind flush to fake evidence. Partial
   response cannot prolong WAITING past H. Unknown state -> fault/no new
   economic owner until native return independently confirmed. Existing
   protective actions keep priority and must meet budgets; during an
   unavoidable shared-bus wait cannot promise instant safety writes.
5. On fault increment receiver-local bus trust revision before callbacks;
   B1 guard checks this revision at admission and pre-wire. No optimistic
   HA state, ACK-only success, or stale response as new data. Responses
   need actual locally correlated generation, transaction sequence, timestamp,
   raw expected register/value, fresh independent physical observation and
   source validity. Bus faults taint affected data; source-reported P1 and
   per-pack BMS/temperature validity independent, existing limits preserved.
   A fresh poll of Deye CAN-reflected data does not prove a new BMS CAN
   frame. Never accept client claims of correlation/timing/source freshness.
   Native reader age not refreshed from discarded/ambiguous frames. Existing
   protective local Deye/BMS/UPS functions not bypassed. Visible bound
   violation or clock/buffer inconsistency immediately latches B1.
6. **Availability / gates:** H + RX quiet/turnaround + worst queue-to-next
   safety read + its full response <= absolute next safety-view deadline
   and existing independent safety action budget. Respect actual elapsed
   sample age: V95 fast BMS view <12s, P1 reporting max age 30s and 22A target,
   action at >=25A/phase (not a 30s permitted overcurrent window), 30% UPS
   native reserve, no Tesla discharge, top100/native PV as before. In
   addition, F9 per-positive-write watchdog expiry+reaction inequality
   must fit. If impossible or unproven, do not admit B1. If bus silence
   exceeds budget while active, do not wait indefinitely in unsafe mode:
   independent validated Deye watchdog expiry/hardware safety required;
   not a promised ESP software-only recovery.
7. Boot/recovery: no old token or queued bytes reused; startup drain requires
   validated initial isolation/horizon (cannot infer from a reboot). Separate
   verified mode-off, unchanged safe native configuration, independent
   physical behavior, attributable data and drained transport before starting
   a new generation or restoring A. No automatic rearm. Existing A remains
   default on current production without this code installed.

### What testing can and cannot establish

Passive capture of the installed single RS485 master's existing traffic
(timestamps last TX bit/DE, first/last RX bit, parser delivery, FC/count,
timeout, scheduler delay, error, source freshness and P1/BMS independent
observations) can give normal/worst **observed** latency and actual read
cadence without extra reads/writes. No electrical access instructed here;
qualified technician, nonintrusive monitor only, no second transmitter.
It cannot prove an absolute upper bound under unobserved faults, firmware
stalls or delayed duplicates. For live B1 a manufacturer-certified or otherwise
defensible bounded device/driver contract, or independently validated
protection architecture that is safe despite arbitrary response ambiguity,
is required. If no equivalent evidence, continue A and develop M2 offline;
deadline is not a safety exemption. No Deye write map/watchdog values chosen.

## Narrow M1c bench implementation

Separate test script (no production YAML): reuse M1a exact source hash checks
and patch, add a host-only opt-in `enable_bench_response_fence` and absolute
complete deadline on actual send; on timeout fence all TX until that
deadline while the real hub receives/ignores old frames and retains the
original queue. Shape checks before parser callbacks, hard deadline for
partial reception, local bench fault epoch. Default bound 0 leaves
existing behavior; opt-in method only available in USE_HOST + bench macro.
Does not implement real bus trust provider, real API, real Deye register
encoder, watchdog, or policy-owner bridge. Host fixture's source and
1200ms complete horizon / 300ms first-byte timer are **synthetic only**;
not candidate settings for installed Deye. No ESP32 build or firmware change
needed for this deliberately host-only test. M1b ESP32 compile evidence
covers M1b source only, not a future integrated M1c hub.

### PTY tests / acceptance
- stale grant after enqueue is denied, next native-like read is delivered;
- valid late FC03 within declared horizon after timeout discarded, fresh
  new response only after drain; no native-like queued read lost;
- late FC16 ACK within declared horizon discarded before next write;
- wrong FC06 echo rejected, no retry, next read after drain valid;
- cancel an in-flight read: valid shell response does not release the active drain early; queued native-like read is preserved;
- deliberately send an identical-shape FC03 response past declared horizon,
  after a later request. Expected negative proof: ambiguity remains.
  **A passing negative test is NOT a safety GO.** No additional wire frames.
- Additional future integrated tests: partial/CRC/noise, late exceptions,
  duplicate after success, unbounded timing/clock/boot, real physical
  DE/TX/flush/overflow, timeout of any legacy command latches B1, source
  quality and no stale publication, preserve native safety cadence. Test
  raw→physical verification and no auto replay; no live inverter test now.

## Handoff / gates
M1c design and isolated host proof may be GO while G1/live NO-GO. M1d at
Medium: actual trusted receiver/epoch integration + measured bound and
read availability (or independently validated equivalent); only implement
verified mode/encoder when G2/G3 authorize. If bound unavailable, no B1
arming; do not extend existing limits. M2 can proceed in parallel using
fake transport contract under same economic writer, native A default,
no HA raw writer. No need to wait for Deye for either development task.
