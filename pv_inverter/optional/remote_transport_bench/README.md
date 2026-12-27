# M1 – Remote transport pre-wire bench (#388)

Draft only, stacked on F8. Source version owner confirmed ESPHome 2026.12.2.
Nothing in this directory is included in YAML. No register encoder for Deye,
HA action, polling, new bus, production build, or update. Bench requires the
explicit EMS_REMOTE_TRANSPORT_BENCH macro; dummy slave 126 and test register
are not intended for any real hardware.

## Decision and small source extension

Reused [F9](https://github.com/Genesisfm/ems/issues/388#issuecomment-8102882554).
Exact source verified via GitHub connector: [modbus.cpp](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/modbus/modbus.cpp),
[modbus.h](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/modbus/modbus.h).
Public queue_pdu/ready_for_immediate_send do not guarantee pre-wire authorization.
The patch script fails closed on either changed source blob (Git blob SHA-1
pinned for BOTH files), verifies unique anchors, modifies only the isolated
source tree requested. No automatic patch in real builds.

The candidate hook runs AFTER turnaround/rechecking tx_blocked, before DE/UART,
and receives actual selected device, slave, immutable PDU and rounded-up
minimum wire time. Existing device default permits as before; server sends
still call with no client. No callback may mutate the hub, yield or block
within the guard. Denial retires the READY command, terminal on_not_sent via
normal sweep; an actual bus deferral remains READY. Targeted
clear_tx_queue_for_device remains silent. Real wire time includes scheduling,
driver and physical settling; wire_us is only a minimum.

Bench adapter reuses F7A/F8, checks receiver scope/lease/caps/actual selected
frame at pre-wire and requires independent proven timing and correlation.
No positive retry, timeout/denial/revoke locks, no fresh ticket without
explicit native and drain evidence. The test only uses dummy FC06 ACK; separate
raw/physical-effect bench events are not evidence of physical readback.
The mock source is NOT a trusted production BMS/P1 provider.
Existing ESP Home clock choice is 64-bit esp_timer_get_time receiver monotonic,
but real ESP clock, reboot identity, trusted local observations and API
ticket service remain to implement, not claimed by this bench.

## Verification and remaining gates

CI checks SHA of source files, applies exact anchors and compiles actual patched
send_frame_, send_next_frame_ and clear_tx_queue_for_device bodies with
a deterministic shim. This tests placement after delay, denial vs deferral,
targeted cancellation, unchanged dummy legacy frame, stale revision, lower
limit, insufficient timing, one pending submission, ACK vs effect,
timeout/no positive retry, in-flight revoke, and mismatch. The shim is NOT the
real hub lifecycle, RTU parser, driver, scheduler or a complete ESPHome build.
Existing F7A/F8/local fallback tests retained.

G1 remains NO-GO until full pinned ESP32-S3 build of the guarded hub, actual
loop-thread/API/boot and trusted data integration, real dummy RTU bus tests
including delayed identical FC03/FC16 responses, actual TX/drain observations,
native reads and callbacks, and defensible deadline/latency measurements.
Late responses can be misassociated even with legacy traffic after a timeout;
prove bounded correlation/drain without dropping native safety reports.
An unresolved state blocks new economic routes, not native hardware protection.
No watchdog settings or Deye write map until G2/G3 independently approved.
M2 may build against fake transport only. No production firmware, CI merge or
hardware actions authorized in M1.
