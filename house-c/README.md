# House C — Consumer and EV

House C demonstrates simulated bidirectional energy transfer with a physical smart-home kit and a Keyestudio KS0559 robot car. The House C Arduino is authoritative for the simulated battery and energy counters. The EV Arduino controls the car locally. An operator confirms arrival and departure in ThingsBoard to set the house simulation's vehicle presence.

## Architecture

| Component | Role |
|---|---|
| [House C firmware](sketch/house_c_consumer/) | Models V2H, H2V, and Auto. Controls the LCD, LEDs and fan, and exchanges newline-delimited JSON over USB at 9600 baud. |
| [EV firmware and hardware](car/) | Follows the line locally. The BT24 exchanges commands, acknowledgements and sensor/motor telemetry over its 9600-baud UART. |
| [House C connectors](gateway/) | A single Windows ThingsBoard Gateway process connects to the house over serial and the EV over BLE FFE1. It publishes the separate `house-c-consumer` and `ev-car` child devices through `gateway-c` via MQTT. |
| [Dashboard and widget](thingsboard/) | Shows simulated energy and physical EV state, routes each control to its own device, and records history through ThingsBoard. |
| [Tests and acceptance](tests/acceptance.md) | Offline model, firmware, gateway, and dashboard checks, plus the physical validation record and outstanding tests. |

The fan uses the smart-home board's supply. Transfer power, Wh, and SOC are simulated. The EV reports its physical sensor pattern and commanded motor efforts.

## Hardware and build prerequisites

Use the Uno-compatible KS0085 board, its sensor shield, and a USB data cable. Both the house and car build for Arduino Uno with the Arduino AVR Boards core (`arduino:avr:uno`). The house LCD uses Frank de Brabander's `LiquidCrystal I2C` 1.1.2. The EV needs the KS0559, its battery supply, line sensors, and BT24 module. The [car guide](car/README.md#hardware-and-configuration) gives the motor and sensor pin map, power requirements, and bench calibration.

Power down before checking or changing wiring. Match the provisional defaults below to the assembled kit and adjust the constants at the top of the sketch if needed. The shared USB serial connection requires the HM-10 module to be unplugged. Parking is an operator input with no house sensor connections. [Keyestudio KS0085 wiring guide, projects 1, 2, 3, 8, and 12](https://wiki.keyestudio.com/KS0085_Keyestudio_Smart_Home_Kit_for_Arduino)

| Component | Provisional shield wiring | Build option |
|---|---|---|
| LCD1602 I²C | GND to G, VCC to 5 V, SDA/SCL to the labelled I²C pins (A4/A5 on Uno). Probes `0x27` then `0x3F`. | `HOUSE_C_ENABLE_LCD=1` |
| White and yellow LEDs | G/V/S to G/V/D13 (white) and G/V/D5 (yellow), active high. | `HOUSE_C_ENABLE_LEDS=1` |
| L9110 fan module | GND/VCC/INA/INB to G/5 V/D7/D6. D7 high and D6 low runs the fan. Both low stop it. | `HOUSE_C_ENABLE_FAN=1` |
| Passive buzzer | G/V/S to G/V/D3. | `HOUSE_C_ENABLE_BUZZER=0` |

Set an option to `0` to disable an unavailable component. Enable the buzzer with `1` only after confirming its wiring. A missing LCD is reported as `not_detected` and the other components continue. The address and LED wiring follow the reference patterns in [House B](../house-b/README.md#sketch).

From the repository root, compile with Arduino CLI or select **Arduino Uno** and **Verify** in Arduino IDE. For an upload during a maintenance window, stop the gateway, close Serial Monitor, and identify the house Arduino's port in Device Manager. The validated house port was COM3. The vehicle has its own [upload procedure](car/README.md#build-and-later-upload).

```powershell
arduino-cli compile --fqbn arduino:avr:uno house-c/sketch/house_c_consumer
$housePort = Read-Host 'Enter the House C Arduino COM port'
arduino-cli compile --upload --port $housePort --fqbn arduino:avr:uno house-c/sketch/house_c_consumer
```

## Application state and outputs

The [energy model](sketch/house_c_consumer/energy_simulation.cpp) owns the phase, presence, power, and energy counters. The LCD, LEDs, fan, optional buzzer, and telemetry read that same state. Presence is manual and initializes to false on every reboot. Select a scenario and Reset before Start. Start arms an empty bay and a confirmed arrival begins transfer automatically.

| Phase | LCD first row | LED behavior | Fan |
|---|---|---|---|
| Initializing | `SYSTEM STARTING` | White slow blink | Off |
| Ready | `SYSTEM READY` | White solid | Off |
| Vehicle detected, disarmed | `EV DETECTED` | Yellow solid | On if enabled |
| Armed and awaiting presence | `WAITING FOR EV` | White slow blink | Off |
| V2H or H2V active | `EV > HOME` or `HOME > EV` | White solid, yellow slow blink | On if enabled |
| Automatic idle | `AUTO IDLE` | White solid | On if enabled |
| Paused | `TRANSFER PAUSED` | White slow blink, yellow solid | Off |
| Manual completion | `RESERVE REACHED` or `CHARGE COMPLETE` | Both solid | Off |
| Departed or stopped | `EV DEPARTED` then `TRANSFER STOPPED` for a stopped run | White solid | Off |
| Blocked or model error | `TRANSFER BLOCKED` or `SYSTEM ERROR` | Yellow or both fast blink | Off |

The departure message holds for 1.5 seconds unless the state changes first. Departure stops an armed or paused session immediately and a later arrival requires another Start. Pause and Stop keep SOC and counters. Resume continues a paused session, including its automatic direction. Scenario selection is allowed while disarmed and preserves SOC and counters. Reset requires a selected scenario and a disarmed session. Only Reset applies its preset and zeros the counters. The LCD's cached second row shows SOC and directional power or fan load. With the buzzer enabled, a new arrival, manual completion, or model error plays a short tone.

## Energy accounting

| Scenario | Reset SOC | Transfer while parked | Cutoff |
|---|---:|---|---|
| V2H | 90% | Up to 8 W, capped at household demand | 30% |
| H2V | 20% | 10 W | 80% |
| Automatic | 50% | H2V at or below 40%. V2H at or above 70% with demand. Idle otherwise. | H2V holds until 60%. V2H holds until 55%. Each then idles. |

Capacity is 50 Wh. An enabled fan represents 8 W whenever commanded on. The model integrates elapsed time at 60× and 100% efficiency. It clips the last increment at the directional cutoff and uses the actual transferred energy for SOC and the Wh counters. H2V and V2H are mutually exclusive. In the default build, uninterrupted V2H moves 30 Wh in about 225 real seconds and H2V moves 30 Wh in about 180. Once initialized, base household energy accumulates whenever the fan is commanded on, including while disarmed with a confirmed vehicle. At manual completion the modeled fan load ends with the transfer. In Auto idle it continues when enabled.

## Serial and operator controls

Open Arduino Serial Monitor at **9600 baud** with **Newline** enabled. Send one command per line. Use a JSON string for `setScenario`, a boolean for presence or charging, and explicit `true` for the momentary controls.

```json
{"method":"setVehiclePresent","params":true}
{"method":"setVehiclePresent","params":false}
{"method":"setCharging","params":true}
{"method":"setCharging","params":false}
{"method":"setScenario","params":"v2h"}
{"method":"setScenario","params":"h2v"}
{"method":"setScenario","params":"auto"}
{"method":"startSimulation","params":true}
{"method":"pauseSimulation","params":true}
{"method":"resumeSimulation","params":true}
{"method":"stopSimulation","params":true}
{"method":"resetSimulation","params":true}
```

Legacy charging commands act only on a selected H2V scenario. `true` uses Start and `false` stops a running or paused H2V session. They preserve scenario, SOC, and energy counters. With V2H or Auto selected, either value returns `scenario_conflict` and leaves the current flow intact. With no scenario selected, `true` reports `setup_required` and `false` is a no-op. Malformed and overlong frames and unsupported parameters are rejected. The device publishes `command_status` (`none`, `applied`, `rejected`) and `command_reason` separately from the transfer interlock `blocked_reason`.

Expect one compact object at boot, after each command or phase transition, and every five seconds when there are no events. Example just after confirmed arrival in an armed V2H run:

```json
{"consumption_w":8,"car_present":true,"charging":false,"vehicle_presence_source":"manual","fan_on":true,"simulation_status":"running","system_status":"v2h_active","display_status":"detected","blocked_reason":"none","scenario":"v2h","energy_mode":"v2h","ev_soc":90.00,"ev_capacity_wh":50,"charge_w":0,"discharge_w":8,"net_consumption_w":0,"h2v_wh":0.000,"v2h_wh":0.000,"transferred_wh":0.000,"consumption_wh":0.000,"command_status":"applied","command_reason":"none"}
```

`car_present` is the last accepted operator input. `fan_on` is the commanded output. `display_status` describes the LCD probe (`detected`, `not_detected`, or `disabled`). `charging` is true exactly when `charge_w > 0`. `net_consumption_w = consumption_w + charge_w - discharge_w`. The two directional Wh counters sum to `transferred_wh` before independent rounding to 0.001 Wh. `ev_soc` is omitted while uninitialized. Use `simulation_status` to mask any previously cached SOC after reboot.

The 127-byte command limit excludes the newline. Telemetry uses a bounded transmit queue and sends only as much as the UART can accept on each loop. Approximating 10 bits per byte, a 500-byte frame takes about 0.52 seconds at 9600 baud. If commands arrive faster than snapshots can be sent, the queue preserves earlier pending snapshots and the latest state. Allow each command's result to arrive before sending the next one.

## Gateway setup

The validated stack uses Windows, Python 3.12, ThingsBoard Gateway 3.8.7, pyserial 3.5, Bleak 3.1.0 and ThingsBoard CE 4.3.1.9. The laptop reaches the shared ThingsBoard server over the team Tailscale network and uses its local Bluetooth adapter for the BT24. Reuse the working `gateway-c` identity and token.

For a new local environment, run these commands from the repository root.

```powershell
py -3.12 -m venv .\house-c\gateway\local\.venv
& .\house-c\gateway\local\.venv\Scripts\python.exe -m pip install 'thingsboard-gateway==3.8.7' 'pyserial==3.5' 'bleak==3.1.0'
```

1. For a fresh install, copy the installed package's default `config` contents into `house-c/gateway/local/`. Use the House C [main gateway template](gateway/tb_gateway.example.json) as `tb_gateway.json` and the [serial template](gateway/serial.example.json) as `serial.json`. Set the ThingsBoard host, `gateway-c` access token, and the actual house COM port in those local files. Install the team [JSON-line converter](../gateway/extensions/serial/json_line_converter.py) into the virtual environment using the [shared file layout](../gateway/README.md#1-install-once).
2. Use the [serial connector runbook](gateway/SERIAL_CONNECTOR.md#installation-after-approval) to stage the reliable configuration alongside the baseline. The example main config uses the team's baseline connector class for this migration. On a working gateway, use its current reliable configuration as the starting point.
3. Use the [EV connector runbook](gateway/EV_BLE_CONNECTOR.md#stage-and-install) and [BLE example](gateway/ev_ble.example.json) to stage the BLE extension alongside that serial configuration. Keep the `ev-car` name and FFE1 characteristic. Set the BT24 address to the attached module if using a replacement. Start the staged configuration as the single `gateway-c` process and verify fresh samples from both children. Close Serial Monitor and the direct BLE verifier before startup.

Keep tokens, actual configs, backups, logs, the local device registry, and the virtual environment under the ignored `house-c/gateway/local/` directory. The checked-in examples use placeholders or hardware defaults. Keep JWTs and browser request captures out of Git.

In the existing RPC debug terminal targeting `house-c-consumer`, enter the method followed by its JSON parameter. For V2H send in order `setVehiclePresent false`, `setScenario "v2h"`, `resetSimulation true`, `startSimulation true`, and `setVehiclePresent true`. Confirm 90% at Reset, `waiting_for_vehicle` before arrival and 8 W discharge after arrival. Let it reach 30%, with 30 Wh discharged and both transfer powers zero.

For H2V send `setVehiclePresent false`, `setScenario "h2v"`, `resetSimulation true`, `startSimulation true`, and `setVehiclePresent true`. Confirm 20% at Reset, 10 W charge and 18 W net while active, and 80% with 30 Wh charged at completion. Wait for updated **Latest telemetry** after each command. The serial connector does not wait for an Arduino RPC reply. [Full acceptance checklist](tests/acceptance.md) · [ThingsBoard RPC debug terminal syntax](https://thingsboard.io/docs/edge/pe/user-guide/rpc/)

## Dashboard

**House C · Energy Management** combines an operating panel with ThingsBoard history charts and an operational samples table. The panel shows simulated energy direction, LCD preview, fan command, expected LED pattern, and manual vehicle presence. Its **EV Vehicle Control** section shows live physical telemetry and commands for `ev-car`. History defaults to 15 real minutes using ThingsBoard timestamps. Cumulative Wh counters appear as individual points so a Reset or reboot does not look like energy flowing backward.

### Import after approval

1. Sign in as a tenant administrator. Open **Resources → Widgets Library → Widgets**, select **+ → Import widget**, and import [house_c_controls.json](thingsboard/widgets/house_c_controls.json) as a tenant widget type. Keep its FQN `smart_grid.house_c_controls`. The dashboard references it as `tenant.smart_grid.house_c_controls`.
2. Open **Dashboards → + Add dashboard → Import dashboard**. Import [house_c_consumer.json](thingsboard/dashboards/house_c_consumer.json) as a new dashboard.
3. Open **House C · Energy Management** and check its device aliases. **House C consumer** resolves to `house-c-consumer` for energy controls and telemetry. **Gateway C activity** resolves to `gateway-c` for its `active` attribute. **EV vehicle** resolves to `ev-car` for physical vehicle controls and telemetry. Check behavior after leaving edit mode. [Widget type import](https://engix-ltd.github.io/docs/user-guide/ui/widget-library/#importing-widget) · [Dashboard import](https://thingsboard.io/docs/user-guide/dashboards/#import-dashboard)

The export targets CE 4.3.1.9 and uses its standard time-series chart, state chart, and time-series table. Import the tenant widget before importing a new dashboard. Node is needed to regenerate or test the exports locally.

### Update an existing Phase 6 import

1. As a tenant administrator, export the existing dashboard and widget type for backup. In **Resources → Widgets Library → Widgets**, open the existing **House C operating panel** with FQN `smart_grid.house_c_controls`.
2. Replace its **HTML**, **CSS**, and **JavaScript** tabs with [panel.html](thingsboard/widgets/house_c_controls/panel.html), [panel.css](thingsboard/widgets/house_c_controls/panel.css), and [panel.js](thingsboard/widgets/house_c_controls/panel.js). Save the same widget type. [ThingsBoard Widget Editor](https://thingsboard.io/docs/user-guide/contribution/widgets-development/#widget-editor-tour)
3. Open the existing **House C · Energy Management** dashboard and copy its UUID from the browser address bar. Run the following in PowerShell from the repository root with a tenant-admin JWT. It adds the EV section in place and keeps the existing dashboard ID and customer assignments. Decode the raw GET and POST response bytes as UTF-8 before parsing JSON. This keeps the title's middle dot intact when Windows PowerShell 5.1 receives JSON without a charset. [Dashboard REST API](https://thingsboard.cloud/swagger-ui/#/dashboard-controller/saveDashboard) · [ThingsBoard REST authentication](https://thingsboard.io/docs/reference/rest-api/#jwt-token-deprecated) · [PowerShell web cmdlet encoding differences](https://learn.microsoft.com/en-us/powershell/scripting/whats-new/differences-from-windows-powershell#changes-to-web-cmdlets)

```powershell
$ErrorActionPreference = 'Stop'
$tbBase = (Read-Host 'ThingsBoard base URL').TrimEnd('/')
$tbDashboardId = ([guid](Read-Host 'Existing House C dashboard UUID')).ToString()
$tbSecret = Read-Host 'Tenant-admin JWT, without Bearer prefix' -AsSecureString
$tbHeaders = @{ 'X-Authorization' = 'Bearer ' + [pscredential]::new('ThingsBoard', $tbSecret).GetNetworkCredential().Password }
function ConvertFrom-HouseCResponse($response) {
    [Text.Encoding]::UTF8.GetString($response.RawContentStream.ToArray()) | ConvertFrom-Json
}
try {
    $evExport = Get-Content -LiteralPath 'house-c/thingsboard/dashboards/house_c_consumer.json' -Encoding UTF8 -Raw | ConvertFrom-Json
    $live = ConvertFrom-HouseCResponse (Invoke-WebRequest -UseBasicParsing -Uri "$tbBase/api/dashboard/$tbDashboardId" -Headers $tbHeaders)
    if ($live.id.id -ne $tbDashboardId -or $live.title -ne $evExport.title) {
        throw 'The dashboard UUID does not identify the existing House C Energy Management dashboard.'
    }

    $exportPanel = @($evExport.configuration.widgets.PSObject.Properties.Value |
        Where-Object { $_.typeFullFqn -eq 'tenant.smart_grid.house_c_controls' })[0]
    $panels = @($live.configuration.widgets.PSObject.Properties.Value |
        Where-Object { $_.typeFullFqn -eq $exportPanel.typeFullFqn })
    if ($panels.Count -ne 1) { throw 'Expected one existing House C operating panel.' }
    $panel = $panels[0]
    $aliases = $live.configuration.entityAliases.PSObject.Properties
    $sources = @($panel.config.datasources)
    if ($sources.Count -lt 2 -or
        $aliases[$sources[0].entityAliasId].Value.filter.entityNameFilter -ne 'house-c-consumer' -or
        $aliases[$sources[1].entityAliasId].Value.filter.entityNameFilter -ne 'gateway-c' -or
        $panel.config.targetDevice.entityAliasId -ne $sources[0].entityAliasId) {
        throw 'Expected the existing House C and gateway datasources and the House C RPC target.'
    }

    $evSource = $exportPanel.config.datasources[2]
    $existingEv = @($aliases.Value | Where-Object {
        $_.filter.type -eq 'entityName' -and $_.filter.entityType -eq 'DEVICE' -and
        $_.filter.entityNameFilter -ceq 'ev-car' -and $_.filter.resolveMultiple -eq $false
    })
    if ($existingEv.Count -gt 1) { throw 'Choose a single EV vehicle alias in the existing dashboard before updating.' }
    if ($existingEv.Count -eq 1) {
        $evSource.entityAliasId = $existingEv[0].id
    } else {
        $evAliasId = $evSource.entityAliasId
        if ($aliases[$evAliasId]) { throw 'The EV alias ID is already in use.' }
        $evAlias = $evExport.configuration.entityAliases.PSObject.Properties[$evAliasId].Value
        $live.configuration.entityAliases | Add-Member -NotePropertyName $evAliasId -NotePropertyValue $evAlias
    }
    $panel.config.datasources = @($sources[0], $sources[1], $evSource) + @(
        $sources | Select-Object -Skip 2 | Where-Object { $_.entityAliasId -ne $evSource.entityAliasId })

    $widgets = $live.configuration.widgets.PSObject.Properties
    $layout = $live.configuration.states.default.layouts.main.widgets.PSObject.Properties
    $slot = $layout[$panel.id].Value
    if (-not $slot) { throw 'The House C panel is missing from the default main layout.' }
    $growth = [Math]::Max(0, $exportPanel.sizeY - $slot.sizeY)
    if ($growth -gt 0) {
        $panelEnd = $slot.row + $slot.sizeY
        foreach ($entry in $layout) {
            if ($entry.Value.row -ge $panelEnd) {
                $entry.Value.row += $growth
                $widgets[$entry.Name].Value.row = $entry.Value.row
            }
        }
        $slot.sizeY += $growth
        $panel.sizeY = $slot.sizeY
    }
    $panel.config.mobileHeight = [Math]::Max($panel.config.mobileHeight, $exportPanel.config.mobileHeight)
    $body = [Text.Encoding]::UTF8.GetBytes(($live | ConvertTo-Json -Depth 100))
    $saved = ConvertFrom-HouseCResponse (Invoke-WebRequest -UseBasicParsing -Method Post -Uri "$tbBase/api/dashboard" -Headers $tbHeaders -ContentType 'application/json; charset=utf-8' -Body $body)
    if ($saved.id.id -ne $tbDashboardId) { throw 'ThingsBoard did not return the requested dashboard ID.' }
    "Updated existing dashboard $tbDashboardId"
} finally {
    Remove-Variable tbSecret, tbHeaders -ErrorAction SilentlyContinue
}
```

4. Hard-refresh that same dashboard and leave edit mode. Run [the dashboard acceptance sequence](tests/acceptance.md#dashboard-acceptance) and the [physical EV checks below](#physical-ev-controls).

### Controls and confirmation

| Dashboard controls | RPC and parameter |
|---|---|
| V2H, H2V, Auto | `setScenario` with `"v2h"`, `"h2v"`, or `"auto"` |
| Vehicle arrived, Vehicle departed | `setVehiclePresent` with `true` or `false` |
| Start, Pause, Resume, Stop, Reset | `startSimulation`, `pauseSimulation`, `resumeSimulation`, `stopSimulation`, or `resetSimulation`, each with `true` |
| Charge on, Charge off, available in H2V | `setCharging` with `true` or `false` |

Reset confirms before clearing an initialized session. Scenario selection preserves SOC and counters. Each request is nonpersistent and one-way, with a five-second ThingsBoard transport timeout. The panel observes fresh device telemetry for up to 20 seconds, including after a transport error. It looks for a newer command status and the requested state. HTTP delivery alone leaves the action pending. The firmware reports the last command status without a per-request ID. Use one operator for live validation.

A delayed Reset observation can include household energy already used by the fan. Look for the preset SOC and zero EV transfer counters, with a visible change from the previous session. If the device already reported the reset state, telemetry may be unable to distinguish a second Reset. A new Arduino initialization clears the pending operation without retrying it. The panel preserves the newest timestamp it has observed for each key and ignores older updates.

House C is live when the system, simulation, scenario, and presence values are each under 15 seconds old. Reset is available for a selected, disarmed scenario before SOC exists. A retained SOC value is hidden while uninitialized and whenever its timestamp predates the reported simulation state. Active flow still requires a single coherent set of transfer readings. Stale House C data hides active flow and disables controls. Keep the browser and gateway clocks synchronized. Gateway activity comes from a separate ThingsBoard attribute and may be unknown or lag behind the house state.

The LCD preview and expected LED pattern are derived from firmware status. The LCD probe confirms detection at startup. The firmware does not publish pin readback, LED enable flags, or fan RPM. Operational samples are timestamped telemetry and can repeat a state or command outcome. Phase 5 has no unique event, boot, or reset ID. The panel does not create one from sampled data.

### Physical EV controls

| Button | Two-way RPC on `ev-car` | Telemetry confirmation |
|---|---|---|
| Start EV | `startVehicle` | `DRIVING` with reported motor effort |
| Stop EV | `stopVehicle` | `STOPPED` or `LINK_LOST` with both efforts zero |
| Reset EV | `resetVehicle` | `IDLE` with both efforts zero |
| Get Status | `getVehicleStatus` | A fresh vehicle sample through the ThingsBoard subscription |

These RPCs take a `null` parameter, use a 5,000 ms timeout, and are nonpersistent. The widget requires the matching Arduino acknowledgement and a coherent telemetry sample timestamped after the request. The browser and gateway clocks must be synchronized. The EV link indicator is derived from telemetry freshness. Readings are hidden after 15 seconds without a current sample. Start is available with fresh `IDLE` telemetry, zero effort, and a valid tracking pattern. After sending Start, the panel requires a confirmed Reset before enabling another Start. No action is retried automatically. Stop remains available while Start is pending or data is stale, provided the EV alias resolves.

1. With the EV powered and wheels lifted, check that `IDLE`, pattern `010` on a centered line, and both zero efforts are visible. Press **Get Status** and verify confirmation after fresh telemetry.
2. Press **Start EV** once. Check that the acknowledgement is followed by `DRIVING` telemetry. Press **Stop EV** and verify that both efforts go to zero. Press **Reset EV** and confirm `IDLE`. Verify that no movement begins until another explicit Start.
3. Turn the stationary EV off and wait for telemetry to become stale. Check that the state and motor readings are hidden and Start is disabled. Power it back on and check that telemetry returns. Confirm that **Vehicle arrived** and **Vehicle departed** still update the House C simulation only when selected manually.

### Validation and local development

Edit the HTML, CSS, and controller in [the widget source directory](thingsboard/widgets/house_c_controls). From the repository root, regenerate or verify the JSON exports and run the offline tests:

```powershell
node house-c/thingsboard/dashboards/build_house_c_dashboard.mjs
node house-c/thingsboard/dashboards/build_house_c_dashboard.mjs --check
node house-c/tests/dashboard_test.mjs
```

The physical House C outputs and five-second telemetry were verified through the serial gateway. V2H, H2V and Auto were exercised on the house simulation. Direct BLE tests verified real sensor readings, START, DRIVING, HEARTBEAT, STOP and RESET. The operator then controlled the physical car from ThingsBoard using **Start EV**, **Stop EV**, **Reset EV** and **Get Status**, with both child devices reporting through `gateway-c`.

The [acceptance record](tests/acceptance.md) gives the build results, offline test commands, and procedures for repeating the physical checks.

## Remaining limitations

- **Automatic parking** is implemented as a three-sensor marker check. The marker, approach, and final stop position still require physical validation on the actual track.
- **180-degree rotation** is a timed, open-loop maneuver. The result depends on traction, battery voltage and motor balance. Calibrate and validate it physically before relying on its final heading.
- **Vehicle arrival and departure** are confirmed manually in ThingsBoard. The EV's telemetry, including `PARKED`, leaves the simulation's `car_present` flag under operator control.
- **Combined V2H/H2V integration** remains pending. Exercise each scenario end to end with the actual EV, manual presence confirmation, the house simulation, both gateway connectors, and the dashboard.

## Troubleshooting

- **House command unconfirmed.** Check that only the serial worker owns the Arduino port, then check its `rpc_ready` and `write_complete` log events. Use the next House C telemetry frame to confirm firmware execution. After an Arduino restart, check fresh `simulation_status` before using a cached SOC. [Serial validation and recovery](gateway/SERIAL_CONNECTOR.md#live-validation)
- **EV command unconfirmed.** Verify that the FFE1 session is ready and `ev-car` has fresh telemetry. A missing acknowledgement leaves the outcome unknown. Check the actual state using Get Status or Stop. An ambiguous Start requires an explicit Reset before another Start from the panel. [BLE validation and recovery](gateway/EV_BLE_CONNECTOR.md#activate-and-verify)
