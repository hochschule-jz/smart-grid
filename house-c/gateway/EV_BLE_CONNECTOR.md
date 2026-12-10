# House C EV BLE connector

`HouseCEvBleConnector` runs alongside the House C serial connector in the existing `gateway-c` process. Gateway 3.8.7 registers `ev-car` as a child from its first valid telemetry. The EV uses the Windows BLE adapter and BT24 FFE1. The energy simulation and its RPCs continue through the existing serial connector. Vehicle arrival and departure are still confirmed manually in ThingsBoard.

## Device interface

The connector forwards the Arduino's `state`, `line` (0–7), signed `left` and `right` motor efforts, and `reason` as ThingsBoard time series. Gateway timestamps the received samples because the Arduino does not have a clock. A disconnected vehicle stops producing fresh telemetry. Monitor the sample timestamp for freshness.

Use **two-way, nonpersistent** RPCs addressed to **ev-car**, with a 5,000 ms ThingsBoard timeout. Use `null`, `{}`, or `true` for the parameter.

| ThingsBoard method | BT24 UART command | Successful response |
|---|---|---|
| `startVehicle` | `START` | `result.command = START`, `result.ack = accepted`. Follow telemetry to confirm `DRIVING`. |
| `stopVehicle` | `STOP` | `result.command = STOP`, `result.ack = accepted`. Verify zero effort in `STOPPED` or `LINK_LOST`. |
| `resetVehicle` | `RESET` | `result.command = RESET`, `result.ack = accepted`. Verify `IDLE` and zero effort before issuing a new Start. |
| `getVehicleStatus` | `STATUS` | `result.command = STATUS`, `result.ack = accepted`, and `result.telemetry` with a fresh sample from the current connection. |

An Arduino rejection or transport failure produces an `error` response. A timeout after transmission leaves the command outcome unknown. Check fresh vehicle state and use a deliberate Stop or Reset as appropriate. The UART protocol echoes a command name without a transaction ID. An ambiguous command retires its BLE session, and the connector does not replay it. Recently submitted Start RPC IDs are checked for duplicates for two minutes within the same process. Configure movement RPCs as nonpersistent so the server does not deliver old requests after an outage.

Discovery and GATT setup each have a 30-second limit. Each round permits three attempts with 1- and 2-second retry delays followed by a 30-second cooldown. On reconnection the connector subscribes and requests fresh status. If it sees a previous maneuver active, it sends STOP before enabling RPCs. The connector renews the firmware lease every 400 ms from the authorized Start through startup, driving, recovery and turning. Stop, Reset, terminal telemetry, or a detected loss of communications ends the lease. A detected Gateway MQTT disconnect also ends the lease. On failure or shutdown, the connector attempts STOP if BLE is still usable and there may be an active maneuver. If STOP cannot be confirmed, the firmware stops on its two-second watchdog and latches link loss. An explicit Reset and a new Start are required after a latched stop.

## Offline validation

Run from the repository root with the existing Windows virtual environment. The connector tests use the installed Gateway loader and RPC classes with a simulated BT24.

```powershell
& .\house-c\gateway\local\.venv\Scripts\python.exe -B house-c/tests/ev_ble_connector_test.py -v
```

## Stage and install

Use PowerShell from the repository root during a maintenance window. The commands below use the reliable serial configuration in `house-c/gateway/local/reliable-config` as the rollback baseline. If the running process uses a different config directory, match that directory to the actual launcher before staging. The staged config contains the existing `gateway-c` token. Keep it private.

```powershell
$ErrorActionPreference = 'Stop'
$evGateway = (Resolve-Path -LiteralPath '.\house-c\gateway').Path
$evLocal = Join-Path $evGateway 'local'
$evBaseline = Join-Path $evLocal 'reliable-config'
$evStage = Join-Path $evLocal 'reliable-config-ev'
$evPython = Join-Path $evLocal '.venv\Scripts\python.exe'
$evExtension = Join-Path $evLocal '.venv\Lib\site-packages\thingsboard_gateway\extensions\house_c_ev_ble'
$evModule = Join-Path $evExtension 'house_c_ev_ble_connector.py'
$evExample = Join-Path $evGateway 'ev_ble.example.json'

if ((Test-Path -LiteralPath $evStage) -or (Test-Path -LiteralPath $evModule)) {
    throw 'The EV staging directory or installed module already exists. Review it before proceeding.'
}
& $evPython -B -c "import sys; from importlib.metadata import version; assert sys.version_info[:2] == (3, 12) and version('thingsboard-gateway') == '3.8.7' and version('bleak') == '3.1.0'"
if ($LASTEXITCODE -ne 0) { throw 'Expected Python 3.12, ThingsBoard Gateway 3.8.7 and Bleak 3.1.0.' }

$evConfig = Get-Content -LiteralPath (Join-Path $evBaseline 'tb_gateway.json') -Raw | ConvertFrom-Json
$evSerial = @($evConfig.connectors | Where-Object {
    $_.type -eq 'serial' -and $_.class -eq 'HouseCSerialConnector' -and $_.configuration -eq 'serial.json'
})
if ($evSerial.Count -ne 1 -or $evConfig.thingsboard.remoteConfiguration -ne $false -or
    @($evConfig.connectors | Where-Object {
        $_.type -eq 'house_c_ev_ble' -or $_.name -eq 'House C EV BLE' -or $_.configuration -eq 'house_c_ev_ble.json'
    }).Count -ne 0) {
    throw 'Use the local reliable serial baseline with remote configuration disabled and no existing EV connector.'
}
$evFiles = @('logs.json', 'list.json') + @($evConfig.connectors | ForEach-Object { $_.configuration })
foreach ($evFile in $evFiles) {
    if ($evFile -notmatch '^[A-Za-z0-9_.-]+\.json$' -or
        -not (Test-Path -LiteralPath (Join-Path $evBaseline $evFile) -PathType Leaf)) {
        throw "Missing or unexpected local configuration filename: $evFile"
    }
}
$evConfig.connectors = @($evConfig.connectors) + @([pscustomobject]@{
    type = 'house_c_ev_ble'
    class = 'HouseCEvBleConnector'
    name = 'House C EV BLE'
    configuration = 'house_c_ev_ble.json'
})
New-Item -ItemType Directory -Path $evStage | Out-Null
if (-not (Test-Path -LiteralPath $evExtension -PathType Container)) {
    New-Item -ItemType Directory -Path $evExtension | Out-Null
}
New-Item -ItemType Directory -Path (Join-Path $evStage 'logs') | Out-Null
foreach ($evFile in $evFiles) {
    Copy-Item -LiteralPath (Join-Path $evBaseline $evFile) -Destination $evStage
}
$evRegistry = Join-Path $evBaseline 'connected_devices.json'
if (Test-Path -LiteralPath $evRegistry -PathType Leaf) {
    Copy-Item -LiteralPath $evRegistry -Destination $evStage
}
[IO.File]::WriteAllText((Join-Path $evStage 'tb_gateway.json'),
    ($evConfig | ConvertTo-Json -Depth 100), [Text.UTF8Encoding]::new($false))
Copy-Item -LiteralPath $evExample -Destination (Join-Path $evStage 'house_c_ev_ble.json')
Copy-Item -LiteralPath (Join-Path $evGateway 'house_c_ev_ble_connector.py') -Destination $evModule
(Get-FileHash -LiteralPath $evModule).Hash | Set-Content -LiteralPath (Join-Path $evStage 'module.sha256')
& $evPython -B -c "from thingsboard_gateway.tb_utility.tb_loader import TBModuleLoader; assert isinstance(TBModuleLoader.import_module('house_c_ev_ble', 'HouseCEvBleConnector'), type)"
if ($LASTEXITCODE -ne 0) { throw 'EV connector import failed. Troubleshoot or roll back before activation.' }
```

## Activate and verify

1. Stop the existing `gateway-c` process in its console and wait for it to exit. Close the direct BLE verifier and Arduino Serial Monitor. Power the EV with its wheels lifted for the initial test.
2. Start the staged configuration in the foreground with the following commands. Use the same block for rollback by selecting `reliable-config` as the run directory.

```powershell
$evLocal = (Resolve-Path -LiteralPath '.\house-c\gateway\local').Path
$evRun = Join-Path $evLocal 'reliable-config-ev'
$evOldConfig = $env:TB_GW_CONFIG_DIR
$evOldLogs = $env:TB_GW_LOGS_PATH
Push-Location -LiteralPath $evRun
try {
    $env:TB_GW_CONFIG_DIR = $evRun
    $env:TB_GW_LOGS_PATH = Join-Path $evRun 'logs'
    & (Join-Path $evLocal '.venv\Scripts\thingsboard-gateway.exe')
} finally {
    $env:TB_GW_CONFIG_DIR = $evOldConfig
    $env:TB_GW_LOGS_PATH = $evOldLogs
    Pop-Location
}
```

3. Check for fresh `house-c-consumer` telemetry and exercise an existing House C RPC. Confirm that `ev-car` appears under `gateway-c` and that the EV telemetry responds when a sensor is covered. Verify `getVehicleStatus` returns the actual pattern with zero effort while idle.
4. With the wheels lifted and the center sensor aligned over a fixed line, call `resetVehicle`, confirm `IDLE`, and call `startVehicle` once. Check the Arduino ACK and then `DRIVING` telemetry. Let it run for more than two seconds to verify that the lease is sustained. Call `stopVehicle` and confirm stopped telemetry with zero effort. Verify that Reset returns to idle without moving.
5. On a lifted-wheel test, interrupt the BLE link during a run with the Arduino still powered. Confirm that the vehicle stops on its own and reports `LINK_LOST` after reconnection if the watchdog expired. If reconnection detects an active maneuver first, verify the connector stops it instead. Check that the EV stays stopped until a deliberate Reset and a new Start. Repeat an orderly gateway shutdown during a run and confirm the wheels stop.

## Rollback

Stop the staged gateway with **Ctrl+C** and wait for it to exit. Run the startup block above using `$evRun = Join-Path $evLocal 'reliable-config'` to restore the previous serial-only gateway. The baseline uses the same token, serial connector, and serial configuration as before. Keep the staged logs and config private for diagnosis. The baseline has no EV connector entry. To remove the installed extension file, verify its recorded hash first.

```powershell
$ErrorActionPreference = 'Stop'
$evLocal = (Resolve-Path -LiteralPath '.\house-c\gateway\local').Path
$evModule = Join-Path $evLocal '.venv\Lib\site-packages\thingsboard_gateway\extensions\house_c_ev_ble\house_c_ev_ble_connector.py'
$evHashFile = Join-Path $evLocal 'reliable-config-ev\module.sha256'
if (Test-Path -LiteralPath $evModule -PathType Leaf) {
    $evExpectedHash = (Get-Content -LiteralPath $evHashFile -Raw).Trim()
    if ((Get-FileHash -LiteralPath $evModule).Hash -ne $evExpectedHash) {
        throw 'The installed extension has changed. Review it before removal.'
    }
    Remove-Item -LiteralPath $evModule
}
```
