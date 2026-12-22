# Smart Grid Balancing rule chain

The combined use case: one rule chain on the server reads all three houses and the car, decides who
charges or discharges, sends the commands back and computes what the settlement takes from or gives
to the grid.

| File | Purpose |
|---|---|
| `smart_grid_balancing.json` | Rule chain export for ThingsBoard CE 4.3.1.9 (generated, do not edit by hand) |
| `scripts/balance.tbel` | The balancing logic. **The rules are the `CFG` block at the top.** |
| `scripts/*.tbel` | The small helper scripts of the other nodes |
| `build_rule_chain.mjs` | Builds the JSON from the scripts: `node thingsboard/rule-chains/build_rule_chain.mjs` |
| `tests/balance_test.mjs` | 21 scenario tests: `node thingsboard/rule-chains/tests/balance_test.mjs` |

## What it does

Every telemetry message from `house-a-producer`, `house-b-storage`, `house-c-consumer` or `ev-car`
runs the chain:

```
Is grid device -> Tag input (a_, b_, c_, ev_) -> To asset smart-grid -> Save inputs
                                                                   -> One run per second -> Load grid state -> Balance
Balance -> Settlement values -> Save settlement          (telemetry on the asset smart-grid)
        -> Has commands -> One RPC per command -> To target device -> Send RPC   (to house B / C)
```

1. The keys the balancing needs are copied with a prefix (`a_production_w`, `b_soc`, `c_ev_soc`,
   `ev_state`, ...) onto one asset, `smart-grid`. So all inputs sit in one place and the settlement
   dashboard can read them from there.
2. Messages that arrive within one second are collapsed into one balancing run.
3. **Balance** loads the latest value of every input, applies the rules and outputs the plan, the grid
   values and at most one command per house.
4. The commands go to the houses as one-way, non-persistent RPCs, the same way the dashboards send them.

## Draft rules (not yet agreed by the team)

All of these are values in the `CFG` block at the top of `scripts/balance.tbel`.

| Situation | Rule | Setting |
|---|---|---|
| Production > household load (surplus) | House C's household is served first, then the EV charges, then house B charges | `surplusOrder: ["ev", "battery"]` |
| Household load > production (deficit) | House B discharges first, then the EV feeds the house (V2H), the grid covers the rest | `deficitOrder: ["battery", "ev"]` |
| Fixed powers | A charger starts at 50 % of its power in surplus/deficit and keeps running down to 30 % | `startShare`, `keepShare` |
| House B limits | 10 W charge, 8 W discharge, 0 to 100 % | `battery*` |
| EV limits | 10 W charge up to 80 %, up to 8 W discharge down to 30 % (house C's own limits) | `ev*` |
| Car arrival | `ev-car` state `PARKED` sets house C's vehicle presence; any other state clears it | `autoPresence`, `parkedStates` |
| Offline house | An input older than 30 s counts as offline (A = 0 W, B and C are not commanded) | `staleMs` |
| Repeats | The same command is not sent again to the same house within 10 s | `commandCooldownMs` |
| Grid charging of the EV | Off. Set e.g. `50` to charge a parked EV from the grid below 50 % | `evGridChargeBelowSoc` |

With today's hardware numbers, house A gives at most 10 W while house C's household takes 8 W once the
car is parked, so the EV practically never charges from surplus alone. Deficit (battery first, then
the EV) works well in a demo. `evGridChargeBelowSoc` is there if the team wants the car to charge anyway.

After changing a rule: run the tests, run the build, import the JSON again (or paste the script into
the **Balance** node).

### How the commands reach the houses

- **House B:** `setMode` with `charge`, `discharge` or `idle`, only when the reported `mode` differs.
- **House C:** house C accepts a scenario change only while no session runs, so the chain moves it one
  step per run: `setVehiclePresent`, then `stopSimulation`, `setScenario` (`h2v` = EV charges,
  `v2h` = EV feeds the house), `resetSimulation` (only if house C was never initialized) and
  `startSimulation`. House C answers every command with fresh telemetry, which runs the next step.
- **House A** and the **car** get no commands.

## Output (telemetry on the asset `smart-grid`)

| Key | Meaning |
|---|---|
| `production_w`, `household_w` | What house A produces and house C's household uses right now |
| `grid_w`, `grid_import_w`, `grid_export_w` | Grid exchange from the reported powers (positive `grid_w` = import) |
| `battery_plan`, `ev_plan` | Decision: `charge`, `discharge` or `idle` |
| `plan_battery_w`, `plan_ev_w`, `plan_grid_w`, `plan_household_w` | Powers the decision aims for |
| `surplus_w` | Production minus the planned household load |
| `houses_online` | e.g. `ABCE`; a `-` marks a house (or the car, `E`) without fresh data |
| `cmd_b`, `cmd_c` (+ `_ts`) | Last command sent to house B and C |
| `a_*`, `b_*`, `c_*`, `ev_*` | Copies of the inputs |

## Install on the server

1. **Entities > Assets > +**: create an asset named `smart-grid` (type `settlement`).
2. **Rule chains > + > Import rule chain**: drop `smart_grid_balancing.json`, then save.
3. Open the **Root Rule Chain**, add a **rule chain** node (Flow) that points to *Smart Grid Balancing*
   and connect **Save Timeseries** to it with the relation **Success**. Save.
4. Check: open the asset `smart-grid` > **Latest telemetry**. `houses_online` and `grid_w` update when
   the houses send.

**Pause the balancing** (e.g. to demo a single house with its own dashboard): on the asset `smart-grid`,
add the server attribute `balancing_enabled` = `false`. The settlement values are still computed, but no
commands are sent. Delete the attribute or set it to `true` to resume.

## Tested

- `tests/balance_test.mjs`: 21 scenarios pass in Node and in ThingsBoard's own TBEL engine
  (`TB_URL=... TB_USER=... TB_PASSWORD=... node thingsboard/rule-chains/tests/balance_test.mjs`).
- End to end on a local ThingsBoard CE 4.3.1.9 (Docker) with simulated houses: sun charges B, dark
  stops it, the parked car sets presence, B covers the deficit, the EV takes over when B is empty
  (V2H), strong sun switches the EV to charging (H2V), and the car leaving clears presence. Each
  command was sent exactly once.
- Not yet tested with the real houses and gateways.

## Known gaps

- House C reports its 8 W household load only while a session runs. While the car is parked, the
  chain plans with 8 W (`householdLoadW`) so the plan does not flip back and forth.
- Without a parked car, house C has no household load, so all of house A's production is surplus.
- The settlement dashboard is not built yet.
