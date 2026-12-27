# F7A: Remote Mode lease/owner guard — offline fixture only (#388)

This is the smallest host-testable C++ decision component for the installation
branch based on 5a8376df5aaf12c38eb94bc76a2549329ae3f409. It is not included by
any ESPHome YAML/package and cannot write, poll, renew, stop, or reconfigure
anything. The existing diagnostic watchdog/fallback and native A are unchanged.

Run `python3 pv_inverter/optional/test_ems_remote_guard.py` using host g++ (C++17).
Existing #264 test remains separate: `python3 pv_inverter/optional/test_ems_local_fallback.py`.
Both are host tests, not ESPHome validation or live acceptance. No new workflow,
dependencies or firmware pin. All example clock numbers are synthetic test values,
not watchdog settings or physical deadlines.

## Boundary contract

- Default disabled; simulated boot locked, native admission requires explicit
  recovery, independent verified native baseline and drained transport.
- The *future trusted receiver adapter*, not incoming HA client values, must
  supply a non-reused boot identity, bounded receiver-monotonic timestamps,
  qualified current scope (owner/generation/session + five revisions), policy
  and observation deadlines, checked physical observations, and exclusive owner
  evidence. The fixture does not implement authentication or source freshness
  validation. Its booleans are synthetic, not proven safety or authorizations.
- The receiver issues a one-shot challenge bound to the exact scope/deadline;
  no reset of TTL at receipt. Request seq strictly advances per session; a
  previous boot/challenge or generation cannot reauthorize. Ticket/revisions
  are checked at acceptance and mock pre-send eligibility. No payload or
  register addresses are present. Changes of revision scope require verified
  exit and new generation in F7A; optimizing consecutive quarter handoffs with
  changed revisions is separate from this fixture.
- Mock events distinguish queued, pre-send, sent, ACK, raw match, physical
  effect match and errors. The last two must be correlated to this command in
  the future real adapter, not HA state/cached samples. Late or mismatching
  callbacks cannot rearm; out-of-order callback for the current challenge
  fails closed. Renewal is not completed until verified and cannot extend
  the previous deadline before verification. Fault/stop blocks further
  simulation; native recovery requires explicit evidence plus a new generation.
- Use receiver monotonic **64-bit** time, e.g. a later verified ESP-IDF monotonic
  clock adapter. Never pass raw wrapping 32-bit millis(); backwards time locks
  the guard. Synthetic test crosses 32-bit wrap using extended time. No
  actual ESP timer, queue/cancellation, poll, register mapping, owner fence or
  physical safety reaction has been implemented.
- For real transport the pre-send decision must be enforced at time of actual
  dispatch (not merely when queued); delayed queued/in-flight frames and safe
  independent Deye expiry are still unresolved. A local loss of ESP/RS485
  cannot be solved by this helper. No automatic positive retry; no automatic
  restore of old limits. Safety and native UPS are not changed.

## Remaining F8/F9 gates

Use #388 phase 5/6 and F7 design; #264 readbacks are unrelated to physical
Remote safety. Establish actual ESPHome version, receiver trust/time/fencing,
protocol and Deye watchdog expiry/reactivity/natively enforced limits on
Robert's own firmware. Deye support may run in parallel; no support wait for
offline work. Independent hardware validation and separate owner approval
remain necessary before any real action. Do not copy timing or payloads from
forum examples. Existing policy/grids/thermal/BMS/EV/UPS and native A remain
authoritative. No code change in Genesisfm/ems, no graph or policy change.
