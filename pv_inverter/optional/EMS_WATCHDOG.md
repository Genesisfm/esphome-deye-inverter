# EMS diagnostic watchdog — installation-specific optional package

Based on the deployed Deye package commit 4f9653fbc16c0817fa07c527a8314e05c09f0e18. No automatic register writes or fallback; keep the local API disconnect override. Only two sensor IDs are added to the existing battery package, with optional raw response callbacks. Never interpret Modbus freshness as verified CAN frame freshness or heartbeat as permission to charge.

## HA REST sensor

Add to the existing sensor: list in Home Assistant (do not duplicate the top-level key):

```yaml
sensor:
  - platform: rest
    name: "EMS Safety Heartbeat"
    unique_id: ems_safety_heartbeat
    resource: !secret ems_watchdog_url
    scan_interval: 5
    timeout: 3
    value_template: "{{ value_json.token if value_json.available else 'unavailable' }}"
```

Set ems_watchdog_url in HA secrets.yaml to the local EMS URL ending in /api/battery-health/watchdog-heartbeat. Use the existing LAN EMS address, not localhost unless HA runs on the same host/network. Verify the actual entity ID sensor.ems_safety_heartbeat before enabling ESP package. No public exposure; token is a diagnostic liveness marker, not a credential. Exclude from recorder if appropriate.

## ESPHome

Keep existing local configuration (including on_client_disconnected: !remove). Pin the commit containing this package and replace the single files value with a list:

```yaml
files:
  - pv_inverter/deye_hybrid_3p_lv.yaml
  - pv_inverter/optional/ems_watchdog.yaml
```

Validate and compile before OTA. Keep system safely stopped during commissioning. Firmware build has not been run here. Verify two distinct tokens are required after restart/expiry, repeated tokens cannot renew, unavailable invalidates, expiry 15s on the ESP; local CCL/DCL raw-read freshness expires after 30s. Test loss of EMS, HA API and Modbus independently under safe conditions. No actual writes and no automatic restart/charge authorization. A local actuator fallback, safe register semantics, readback and commissioning remain separate work.
