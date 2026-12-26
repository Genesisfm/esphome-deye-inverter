# M1d – passive timing evidence and integrated compile

The first practical step is an opt-in passive monitor using ESPHome **2026.12.2**
native `modbus_monitor`. It can operate with **unpatched stock ESPHome**; the
existing Modbus hub and controller remain in charge. See exact upstream
[monitor schema](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/modbus_monitor/__init__.py)
and [request/response callbacks](https://github.com/esphome/esphome/blob/2026.12.2/esphome/components/modbus/modbus.cpp).
No new polls, writes, safety provider, storage, transport timing setting or
actuator. Configuration is not included by default. Never enable the dummy
bench source on the installation.

`pv_inverter/optional/ems_modbus_timing_monitor.yaml` targets existing
`modbus_1`, slave 0x01 by default. Only once separately reviewed, compiled with
the actual installation configuration, and approved for a diagnostic-only
firmware update, include that file in the existing package list. This does
not authorize Remote Mode. The two diagnostic text sensors publish locally
every 60 s without generating a wire frame. Values reset on ESP reboot.

- tx: existing requests, including pre-existing retries; pair: parser-associated
  callbacks (including exceptions or canceled shells); unpaired: previous
  selected-slave request not paired by the next selected-slave transmit.
  open/open_ms: most recent unpaired request still outstanding in observer,
  NOT an assertion that the hub still awaits RX. Exception/mismatch/other
  excluded from the histogram.
- max and p95/p99 upper histogram buckets (ms), only shape-compatible observed
  callbacks; 5001 denotes >5000ms, 0 with samples=0 is no data.
  Time starts at callback after send, ends at callback after parse and terminal
  processing. It includes processing/scheduling but is NOT full queue latency
  or a proven last-bit-to-last-bit bound. With DE control the TX callback
  follows flush; without it transmission may still be ongoing.
- Native Cap Read Age: age in seconds of associated FC03 replies covering
  registers 108/109/128; unknown until observed. This is not independent
  register truth, nor freshness of pack BMS, SOC, P1 or temperature.
- Native warnings/CRC/timeout logs remain necessary: the monitor cannot see
  all unmatched frames, distinguish cancel from timeout, or identify
  same-shape delayed responses. Missing samples cannot establish a maximum.
  No automatic adjustment of watchdog, fence, safety or existing timeout.

CI exercises the actual M1c host parser with the monitoring callbacks added,
using unchanged dummy RTU sequence and asserting counters plus no extra TX;
the out-of-bound negative case intentionally remains. Also compile full
ESP32-S3/ESP-IDF with M1c patch present but inactive, disabled dummy remote
device and monitor. No API/wifi/OTA or hardware. Production monitoring does
not need M1c patch; ESP32 build of inactive fence is not proof of enabled
fence on ESP32.

Remaining M1d/G1: real receiver identity/typed API and independent local
safety provenance, live admission, queue/read-cadence and complete bound
(or demonstrably safe architecture despite ambiguity). G2–G4 still require
separate physical evidence. Do not equate wider observation windows with
longer operative timeout/lease. M2 remains offline. 
