# Remote battery power receiver — #388, work package B

Normal controller transport, not a commissioning mode. Default disabled;
do not set the qualification substitution on a deployed inverter based on
CI. Use the existing native bundle, stock Modbus client and secured HA API.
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
a second hub or old remote_m1e. Keep ems_remote_power_qualified false.
The CI fixture compiles this exact pairing with the local external component. Keep the
old working EMS/firmware together until verified native and no pending owner;
save both configurations. No firmware update is a stop or rollback proof.

Actions: ems_remote_power_status (RAM-only), ems_remote_power_command (typed
SET/STOP/OBSERVE/RELEASE, boot, owner, monotonic sequence, signed word). Status and
receipt are distinct from raw verification and physical measurements.
The EMS must separately confirm native operation and physical context
before releasing its durable owner. No API credentials or installation
permissions are introduced. Restrict HA and ESPHome access.
