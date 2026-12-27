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
