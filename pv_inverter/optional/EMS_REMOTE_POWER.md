# Remote battery power receiver — #388, work package B

Normal controller transport, not a commissioning mode. No autonomous activation at boot;
do not infer physical qualification from CI. Use the existing native bundle, stock Modbus client and secured HA API.
The companion EMS must hold the exclusive durable owner before dispatch.

Deye three-phase map p41 describes battery-side power strategy (1104=1,
1105=2); 1109 is signed 0.1% of rating (-1200..1200 in the map). The 15 kW
candidate uses 15 W/word, negative charge, positive discharge, limited to
nominal power. Source: https://download.axilogi.com/DEYE/Other/MODBUS_RTU.pdf#page=41 .
Other-installation report: https://gathering.tweakers.net/forum/list_messages/2177594/70 .
Neither proves actual firmware sign, rating basis, AC/DC behavior, SOC/UPS,
phase allocation, no-export behavior, watchdog refresh/expiry or fallback.
The 60 s setting is inherited from the earlier zero path, not a proven
failure deadline. Qualification must cover all these points, including
whether native current caps remain effective in Remote. Do not treat
qualification as a field toggle or proof by itself.

Receiver stages from a fresh FC03, activation last, verifies writes via FC03.
A normal unchanged target does not write 1109 or 1100. Direction reversal
stages zero first pending verified semantics. An admitted controller cycle
can refresh only 1101 when due (qualification required); it also reads back
the mode and power contract. Existing heartbeat/local readback ages and a
15 s controller-cycle lease bound local authority. Loss of either invokes
the same single stop sequence, no blind replay. A stop/readback is not
independent physical proof, and a powered-off ESP or disconnected RS485
cannot perform a local write. Hardware watchdog and independent protection
remain necessary. Stock RTU parser association cannot rule out equal-shape
late frames. A receiver boot change never replays a command.

For the future paired installation: keep the current native bundle and
local device parameters. Add optional/ems_remote_power.yaml to that same
package file list; point external_components at the same reviewed repository/commit,
path components, and select ems_remote_power only. Do not add
a second hub or old remote_m1e. Keep ems_remote_power_qualified and ems_remote_power_supervised_charge false for EMS-managed authorization.
The CI fixture compiles this exact pairing with the local external component. Keep the
old working EMS/firmware together until verified native and no pending owner;
save both configurations. No firmware update is a stop or rollback proof.

Actions: ems_remote_power_status (RAM-only), ems_remote_power_command (typed
SET/STOP/OBSERVE/RELEASE, boot, owner, monotonic sequence, signed word). Status and
receipt are distinct from raw verification and physical measurements.
The EMS must separately confirm native operation and physical context
before releasing its durable owner. No API credentials or installation
permissions are introduced. Restrict HA and ESPHome access.

## B.1 installation template (remote deliberately disabled)

This is the full template based on the checked-in sanitized compile profile
and existing native bundle, not a byte-for-byte export of the local device.
Use the reviewed merged ESP SHA in both places. Preserve the existing
device name, secrets, extra local packages and settings; the secret names
below are illustrative bindings to the existing values, not new credentials.
Never use the public CI credentials. Compile the actual resolved YAML first.

```yaml
substitutions:
  name: !secret deye_node_name
  friendly_name: "Deye Monitor"
  wifi_ssid: !secret wifi_ssid
  wifi_password: !secret wifi_password
  api_key: !secret deye_api_key
  fallback_password: !secret deye_fallback_password
  modbus_inverter_address: "0x01"
  safe_mode_delay: 600s
  enable_sync_time: false
  ems_remote_power_qualified: "false"

packages:
  deye:
    url: https://github.com/Genesisfm/esphome-deye-inverter
    ref: "<reviewed-merged-ESP-SHA>"
    files:
      - pv_inverter/deye_hybrid_3p_lv_ems.yaml
      - pv_inverter/optional/ems_remote_power.yaml

external_components:
  - source:
      type: git
      url: https://github.com/Genesisfm/esphome-deye-inverter
      ref: "<reviewed-merged-ESP-SHA>"
      path: components
    components: [ems_remote_power]

esp32:
  variant: esp32s3
  framework:
    type: esp-idf

uart:
  tx_pin: GPIO17
  rx_pin: GPIO18
modbus:
  flow_control_pin: GPIO21

wifi:
  power_save_mode: none
  fast_connect: false

text_sensor:
  - platform: debug
    reset_reason:
      name: "ESP Reset Reason"
      entity_category: diagnostic

number:
  - id: !extend maximum_battery_charge_current
    min_value: 0
    max_value: 120
    step: 1

logger:
  level: INFO
```

Check the actual board, bus pins, caps, entity names, device credentials and
unrelated local settings against the working configuration; do not assume the
fixture values are current settings. Keep the existing safety heartbeat and
native maintenance/readback/diagnostic contracts. Remove obsolete P2/P3 HA
trial entities only after confirmed native recovery. The status action now
also exposes last transmitted register/value, watchdog and lease ages,
without any new Modbus request. No firmware upload by B.1.


## Separate supervised charge authorization

`ems_remote_power_supervised_charge` defaults to false. It is mutually exclusive with `ems_remote_power_qualified` and is not physical qualification. The existing authenticated API and same normal driver allow one negative target (-33..-1) on an unused boot, no renewals or further SET, and the original local lease and negative recovery path. Status reports the distinct scope and whether it is still available. No extra reads or diagnostic writes. An independently assessed on-site safety envelope and compatible boot-bound EMS permission are required before any physical use; the candidate 495 W command cap is not a guaranteed physical limit. Neither enable on upgrade nor infer full release from this permission.

## Normal EMS operator permission (#388)

The authenticated EMS can now carry explicit normal permission in the existing command action as `SET_NORMAL`, with exactly the same boot, durable owner, sequence, signed word, local health check, register driver and lease. No extra Modbus request, arming timer or persistent ESP permission. The optional module advertises `ems_release_supported` (false if legacy supervised charge is configured); `operator_normal_owner` identifies an accepted RAM owner, not proof of physical effect. Legacy `qualified` remains unchanged and is not fabricated. With both legacy substitutions false, old SET remains rejected; only the explicit normal operation can start. Negative STOP/OBSERVE/RELEASE remain available for durable recovery even after a receiver reboot; no positive replay. The existing physical qualification requirements remain installation-specific; permission is not proof of qualification. Robert confirmed the prior charging, physical limits and autonomous fallback tests on 2027-01-01; this is owner attestation, not new independent measured evidence. Use the paired EMS release after the installation's assessment, not on unrelated unassessed inverters. Restrict access to the existing HA/ESPHome API. No new YAML settings are needed: update both package/component refs to the reviewed compatible ESP commit while retaining local settings. No hardware upload or physical test by this change.

## Queued reduction (#588)

The paired normal Battery Side owner advertises `queued_reduction_supported`.
`REDUCE_QUEUED` consumes the next sequence only within that pending transaction.
Both the confirmed output and any FC16 handed to the bus (through its FC03)
must lie between zero and the new signed word at admission. Otherwise the
driver starts its existing stop and declines the command. No ordinary SET
fallback. A successful service reply is still pending until final readback.
Existing local checks, owner, lease/progress, watchdog and transport apply.
Software candidate only. No installation or hardware qualification implied.

## Normal pending transaction renewal (#388)

The 15 s lease is unchanged. Normal SET for the exact existing owner/word with a new sequence can renew during ENTERING or APPLYING when ACK/verified-read progress has increased since the last admitted cycle and the lease is still valid. A same-target renewal leaves the queue untouched. EMS revalidates the normal target using the same controller cycle; local health still bounds wanted and confirmed words. Legacy supervised charge cannot renew. Lack of progress, expiry and local fault still stop; the RAM-only status exposes `pending_renewal_available` and `stop_reason`. This addresses the field trace on 1 January 2027 where normal staging took longer than the original first lease. No new physical qualification or test.

## Paired V128 real-time reductions and readback evidence

An authenticated normal SET or SET_NORMAL can lower the magnitude of an
ENTERING or APPLYING target in its current direction down to zero. The
existing boot, exclusive owner, increasing sequence, local safety and live
15 s lease checks still apply. The status field `pending_reduction_available`
allows a compatible controller to distinguish this from the older exact-word
renewal. A reduction with no new ACK or verified read leaves the current
lease deadline unchanged. The ACTIVE submission path also checks the same
15 s deadline before renewal. A command at or past expiry invokes the usual
stop even if the next supervision tick has not yet run. A higher target or
reversal must wait for ACTIVE
or use the existing safe stop path as appropriate. Never treat a lower request
as proof that a physically unsafe old word has already been replaced.

Before dispatch, the receiver coalesces the final 1109 pair while retaining
any required zero stage. Once dispatched, the original value is checked against
its own FC03 before the smaller delta. A block check already in flight is
similarly bound to its old target. Local limits apply to the requested word,
the last confirmed word and any started 1109 command still awaiting readback
(`unverified_word`, signed, otherwise the confirmed word). STOP and loss of
local health or authority cancel queued changes. Watchdog scheduling and the
60 s setting are unchanged. The supervised scope has no reduction permission.

The first FC03 mismatch is retained through STOP and RELEASE until a fresh
entry. `mismatch_register` is zero when absent. `mismatch_expected` and
`mismatch_actual` are raw unsigned register values. For 1101, expected is
the upper bound and the valid range is 1 through 60. These diagnostics reuse
the transaction's reads. An unexpected 1100 value of zero shows loss of
Remote mode without attributing it to a particular cause. There is no new
Grid Side operation or qualification. Update both existing package and
component refs together after verified native handoff. No new settings.

## Native re-observation after an immediately preceding verified release (#388)
If a normal new entry sees unexpected 1100=1 before its own activation, after a verified native release in the same receiver boot, the driver keeps FOREIGN_MODE and all positive operations blocked. The existing OBSERVE service can read 1100 again for the exact owner with a newer sequence, with no register write. Only FC03=0 returns NATIVE; the EMS must independently confirm fresh physical safety before RELEASE and calculate a new normal request. A persistent mode 1, any other unexpected mode, a cold foreign entry or an uncertain activation retains the fault; never write 1100=0 to a foreign owner. No lease, watchdog, local bound or configuration change. Read-only recovery is not proof of why the inverter reported mode 1.

## Independent register diagnostics
The native package polls the documented Remote register ranges even in alarm, idle and TOU. The Remote driver provides a queue-idle predicate only; diagnostics yield to any queued/in-flight Remote operation and never modify driver state or renew authority. See [native diagnostics](EMS_NATIVE.md#read-only-remote-register-freshness-388). Update the existing package and component refs together; no new YAML setting or additional control condition.

## Candidate manual Grid Side zero (#388)

Paired EMS MANUAL command only, with the same existing operator owner, transaction, local supervision, lease, watchdog and STOP/native/RELEASE. No automatic activation, no persistent trial setting or second transport. A candidate Grid Side zero target is not a battery HOLD: the receiver checks the Grid Side selector, combined phases and 1111 readback separately; it uses actual signed battery power from the existing poll against verified native/CAN current limits (same source age bound as voltage), not the numerical zero setpoint. EMS must additionally enforce the independent JK directional currents, P1, SOC, priorities and dynamic thermal bounds. Directional submode 1105 remains battery-side; no assumption about its applicability in Grid Side. Renewing the same net target never rewrites 1111; existing watchdog refresh and actual changed parameters are counted separately.

Physical qualification remains installation-specific. The owner states that independent physical current limiting is active; a register ACK, simulator or CI is not evidence that the actual hardware maintains that limit. Only a suitably bounded, locally supervised commissioning trial can establish the intended net point/physical behavior on this firmware. Do not select AUTO Grid Side or bypass existing safeguards. Paired EMS release and actual practice result required before production AUTO development.
