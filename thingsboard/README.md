# ThingsBoard

Exports from the ThingsBoard CE 4.3.1.9 server (tenant "Smart Grid"):

- `rule-chains/`: the energy-balancing rule chain and per-house chains (JSON export)
- `dashboards/`: per-house dashboards and the settlement dashboard (JSON export)

Check exports for credentials before committing.

## Rule chains

| File | Does |
|---|---|
| `rule-chains/smart_grid_balancing.json` | Combined use case: balances A, B, C and the car, sends `setMode` to B and the EV steps to C, writes grid import/export to the asset `smart-grid`. Rules, install steps and tests: [rule-chains/README.md](rule-chains/README.md) |

## Dashboards

| File | Shows |
|---|---|
| `dashboards/house_a_producer.json` | House A solar production (W), raw light level, 15-minute production history, reported yellow LED state and on/off controls (RPC `setLed`) |
| `dashboards/house_b_storage.json` | House B: state of charge, charging and discharging power, energy stored and free capacity (50 Wh battery), mode buttons (RPC `setMode`), charge level and power chart, mode history |

Import: ThingsBoard > **Dashboards** > **+** > **Import dashboard** > drop the JSON file > **Import**.
Each dashboard finds its device by name (`house-a-producer` or `house-b-storage`).
House A's controls send `setLed` with `true`, `false`, or `"auto"`. Its cards show the physical pin state (`led_on`) and selected control mode (`led_mode`). The button for the selected mode is disabled.
House B's buttons send `setMode` as a two-way RPC; Charge is disabled at 100 %, Discharge at 0 %, Idle while idle.
