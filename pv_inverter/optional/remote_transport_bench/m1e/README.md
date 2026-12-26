# M1e – real ESPHome native API boundary (not live B1 authorization)

ESPHome 2026.12.2 supports [typed native actions and responses](https://esphome.io/components/api/#user-defined-actions).
Exact source: [actions schema / api.respond](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/api/__init__.py),
[aioesphomeapi 46.34.0 execute_service](https://github.com/esphome/aioesphomeapi/blob/v46.34.0/aioesphomeapi/client.py).
Use the existing encrypted HA connection: no new listener/REST server/writer
on production. Actual actions/response data are compiled from the same
common api_actions.yaml in host and ESP32 configurations. No user-facing
generic raw register or safety override action.

| Action | Fields | Meaning |
|---|---|---|
| ems_remote_status | none | receiver boot, monotone time, current state, diagnostics |
| ems_remote_prepare | owner, generation, session, revisions | ask receiver for immutable scope-bound ticket |
| ems_remote_submit | boot, challenge, deadline, sequence, scope as above, six semantic milli-unit values | ask to enqueue; never raw/effect confirmation |
| ems_remote_revoke | boot | local negative action only; no verified native return |

All identifiers including the five revisions are canonical unsigned decimal strings
(no leading zero, sign, exponential, overflow; scope/boot/challenge/deadline/sequence nonzero).
Five revisions may contain zero. Native int32 values use explicitly named semantic
milli-watts, milli-amps and milli-percent, **not Deye register scaling**. EMS must
quantize downward safely once before submission and use the exact same immutable
values in own verification; no upward rounding or optimistic reissue. No API
caller can supply a trusted limit, lease duration, native confirmation, bus bound,
BMS/P1 safety Boolean, raw status or physical effect. A transport-level successful
response only means the call completed: read semantic accepted/reason/state, never
infer hardware from HTTP/API or QUEUED/ACKED. The host status carries the immutable last accepted ticket/scope/sequence alongside state; this is an observation, not an ACK event timestamp or raw/effect receipt. Ticket deadline is monotone receiver
time, not HA/UTC. The later real provider must independently bind authorized scope,
local limits and remaining hazard budget; no current API call establishes them.

**ESP32 stock path** builds actual API on representative user's existing config +
passive monitor. Reads local timestamps already maintained by #264 (heartbeat,
combined CCL/DCL, native cap/relay readback) on status; not a new polling loop.
These observations do not prove per-pack BMS/P1 safety, RTC watchdog, native
mode, source integrity, bus response bound, or authorization. ESP boot nonce
generated from esp_random (zero yields no usable ticket; not a security
credential). No Modbus device/writer constructed on ESP32; prepare/submit refuse
even syntactically valid inputs. Revoke has no route and does not claim physical
return. No deployed package or change to installed #9. All API clients capable
of accessing the ESP generally share connection authority; encrypted API is not
proof of exclusive EMS ownership. No live authorization.

**Host only** exact M1c patch + actual BenchRemoteDevice, synthetic local source
with fixed scope/caps and dummy slave 126. Actual encrypted TCP API invokes
the same wrapper, PTY must see only one valid dummy FC06; malformed/stale/replay
inputs, wrong boot and cap increases denied. ACK visible separately from raw or
effect; revoke faults local guard and prevents re-arm. No client action can fake
raw or physical effect. M1c response bound is synthetic, full real safety and
physical behavior unproven.

Remaining: attach actual certified receiver provenance, actual encoder/driver
and bounded independent return (G1-G4), EMS adapter to actual response path
with separate authorization; no stock live write/OTA in this PR. No waiting
for external support to develop; do not make a dummy or API proof into a
Deye or live safety proof.

## Optional integration package

`pv_inverter/optional/ems_remote_mode_api.yaml` includes the shared native actions and the actual existing #264 local evidence callback. The component is loadable directly from this repository (git external_components source, path `pv_inverter/optional/remote_transport_bench/m1e/components`, components `[remote_m1e]`, exact reviewed SHA). Add the package only after separate installation review/approval; currently no writer and no admission on ESP32. CI uses the same package and local component. The component mirrors the two existing F7/F8 headers byte-for-byte; CI `cmp` refuses divergence. Only CI host stages the bench transport header; the stock component is self-contained and does not contain that header or a Modbus writer. A production package pin may later be reviewed separately; no user upload requested by this PR.
