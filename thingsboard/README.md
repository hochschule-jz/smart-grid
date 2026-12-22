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
| `dashboards/smart_grid_overview.json` | Shared dashboard for the combined use case: animated energy flow (house A, B, C, EV car, grid), grid import/export, production and household load, both batteries, one status card per house and the car, power and state-of-charge history, and the decisions of the balancing rule chain. Built by `dashboards/build_smart_grid_dashboard.mjs` (do not edit the JSON by hand) |

Import: ThingsBoard > **Dashboards** > **+** > **Import dashboard** > drop the JSON file > **Import**.
Each dashboard finds its device by name (`house-a-producer` or `house-b-storage`).
The overview reads the asset `smart-grid` (written by the Smart Grid Balancing rule chain) and the devices `house-a-producer`, `house-b-storage`, `house-c-consumer` and `ev-car` directly, so the house cards also work before the rule chain is installed. It has no buttons: the rule chain sends the commands. A house without data for 30 s turns grey and its card shows **Offline** with the last known values (hover for the time). To change it, edit the build script and run `node thingsboard/dashboards/build_smart_grid_dashboard.mjs`.
House A's controls send `setLed` with `true`, `false`, or `"auto"`. Its cards show the physical pin state (`led_on`) and selected control mode (`led_mode`). The button for the selected mode is disabled.
House B's buttons send `setMode` as a two-way RPC; Charge is disabled at 100 %, Discharge at 0 %, Idle while idle.
