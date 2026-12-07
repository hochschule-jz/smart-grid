# ThingsBoard

Exports from the ThingsBoard CE 4.3.1.9 server (tenant "Smart Grid"):

- `rule-chains/`: the energy-balancing rule chain and per-house chains (JSON export)
- `dashboards/`: per-house dashboards and the settlement dashboard (JSON export)

Check exports for credentials before committing.

## Dashboards

| File | Shows |
|---|---|
| `dashboards/house_b_storage.json` | House B: state of charge, charging and discharging power, energy stored and free capacity (50 Wh battery), mode buttons (RPC `setMode`), charge level and power chart, mode history |

Import: ThingsBoard > **Dashboards** > **+** > **Import dashboard** > drop the JSON file > **Import**.
The dashboard finds its device by name (alias filter on `house-b-storage`), so no IDs need to be edited.
The buttons send `setMode` as a two-way RPC; Charge is disabled at 100 %, Discharge at 0 %, Idle while idle.
