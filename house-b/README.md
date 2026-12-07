# House B: Storage (Julian)

Virtual battery: state of charge, charging and discharging; LEDs or LCD show the level, a button for manual input.

- ThingsBoard device: `house-b-storage`, via gateway `gateway-b`
- Sends: `soc` (percent), `charge_w`, `discharge_w`
- Receives: `setMode` (charge, discharge, idle)

Put the Arduino sketch in `sketch/` and the gateway config (token removed) in `gateway/`.
