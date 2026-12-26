# M1b isolated full build / real host RTU negative proof

Owner issue [#388](https://github.com/Genesisfm/ems/issues/388#issuecomment-8103014908).
Stacked on M1a PR #5. Reuses its version-locked source patch and bench guard.
CI installs patched 2026.12.2 from the checked-out source, compiles separate
ESP32-S3/ESP-IDF (Waveshare pins) and host configurations; never uploads, publishes,
uses real WiFi, HA credentials or a production device. No YAML used by installation.
ESP32 runtime only constructs a disabled bench device with an ESP monotonic clock
and random boot identifier. It issues NO tickets and never queues a frame.
Random boot ID collision/lifetime semantics and trusted production data still
require evidence. No actual HA entry point or encoder for Deye; no fabricated
"trusted" production limits. The host-only scope/limits and PTY frames are
synthetic. Only a temporary pseudoterminal named /tmp/ems-m1b-rtu is opened by CI.

Full host build uses the same patched hub with actual parser, queue, callbacks,
UART component and OS serial PTY (not the M1a C++ shim). Tests:
1. Admit synthetic dummy FC06, then change revision before wire. Only native-like
   FC03 reaches wire; remote fault-lock and native-like response observed.
2. Withhold old FC03 response, confirm one send/no retry, queue another FC03 on
   same dummy slave with different register. Send old valid CRC response after
   new request and confirm actual parser accepts it: **negative evidence**.
3. Same for FC16 identical start/count but different value. Old ACK accepted
   by parser: **negative evidence**. No post-test transmissions.
These intentionally unsafe communication sequences take place ONLY on the
simulated PTY. No real Deye register addresses or actuation.
Passing the negative tests is not a safety GO.

Implication: device-scoped clear and pre-wire admission fix stale queued writes,
but cannot alone guarantee response correlation after a lost response. RTU
does not encode the initiating read address or FC16 written values in the ACK;
late replies of same slave/function can also corrupt the existing native
read path. Do not solve this by delaying normal safety reads arbitrarily or
by assuming a guessed silence interval. A verified upper limit on all relevant
device responses/drain (or different independently proven protocol mechanism)
and measured permitted safety-read latency are required before real deployment.
Until then no B1 writes, keep existing A. An ESP watchdog may revoke permissions
but cannot undo a transmitted RTU frame or force an unresponsive inverter
to exit; the independent Deye expiry gate remains.

M1b build and host tests do not prove physical timing, RS485 direction/flush,
ESP32 runtime clock behavior, real sensor provenance, encrypted API authorization,
CAN freshness or production safety. G1 remains NO-GO until those remaining
transport/receiver conditions are closed; G2–G4 remain separate. M2 may proceed
only against fake transport. No need to wait for support for offline work.
