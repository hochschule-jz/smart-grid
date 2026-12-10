# House C serial connector

`HouseCSerialConnector` is the House C extension for Gateway 3.8.7, Python 3.12 and pySerial 3.5. It uses the installed JSON-line uplink converter, the existing connector ID and device name, and the eight methods already listed in `serial.json`. The Arduino still publishes its five-second telemetry and command outcomes. A two-way ThingsBoard caller can inspect the serial result. The existing dashboard continues to confirm actions from telemetry.

The connector thread owns the configured COM port for its lifetime, including opening, reading, writing and closing each handle. Windows opens the handle exclusively. After a serial error or 15 seconds without valid telemetry, the worker closes the handle and reconnects with backoff from 0.5 to 8 seconds. The worker keeps partial uplink lines across short reads and discards an overlong line through its next LF. Reads use a 50 ms timeout and writes use a one-second timeout, configured when the handle opens.

The worker requests inactive DTR and RTS before opening. If the board or driver requires other idle states, an approved bench trial can set optional Boolean `dtr` or `rts` values on the device entry in the **staged** serial configuration. An Uno-compatible board can still reset on open due to a driver transition. Acceptance waits at least one second after opening and for a complete, non-initializing firmware frame observed after that interval. A fresh firmware initialization also clears pending commands on an open connection. [pySerial line-state behavior](https://pyserial.readthedocs.io/en/latest/pyserial_api.html#serial.Serial.open)

The FIFO accepts up to 16 commands. A queued command has at most two seconds to start, capped by the request timeout as supplied by the gateway. A new connection starts with an empty queue. A full host write returns `transport: written`, the requested and actual byte counts, and `arduino_execution: unconfirmed`. A short write or exception fails the command and closes the handle. Codes such as `port_unavailable`, `firmware_not_ready`, `connection_lost`, and `queue_expired` describe where the operation stopped. The firmware has no per-request ID or command acknowledgment. After a partial write its parser can still hold an unterminated prefix, so inspect firmware telemetry after reconnect before issuing a new command. The worker does not resend a previous RPC.

The local connector log records UTC timestamps, a worker session and connection IDs, recognized RPC method names and numeric request IDs, port transitions, complete and failed writes, valid telemetry metadata, and firmware initialization. It omits raw RPC parameters, telemetry payloads, and exception messages. The boot signature cannot distinguish DTR auto-reset from external reset or power loss.

## Offline validation

Run from the repository root with the existing local virtual environment. The test substitutes in-memory serial ports and uses the installed ThingsBoard classes and JSON-line converter.

```powershell
& .\house-c\gateway\local\.venv\Scripts\python.exe -B house-c/tests/serial_connector_test.py -v
```

## Installation after approval

Run in PowerShell from the repository root during a maintenance window, after stopping the existing House C gateway in its own console and closing Serial Monitor. Confirm the old gateway has exited before starting the new one. The following stages private copies of the active configuration inside the ignored local directory. The original configuration files serve as the rollback baseline and also have explicit backups in the staging directory. Keep that directory private because the copied main config contains the existing token.

```powershell
$ErrorActionPreference = 'Stop'
$houseCGateway = (Resolve-Path -LiteralPath '.\house-c\gateway').Path
$houseCLocal = Join-Path $houseCGateway 'local'
$houseCStage = Join-Path $houseCLocal 'reliable-config'
$houseCExt = Join-Path $houseCLocal '.venv\Lib\site-packages\thingsboard_gateway\extensions\serial'
$houseCModule = Join-Path $houseCExt 'house_c_serial_connector.py'
$houseCPython = Join-Path $houseCLocal '.venv\Scripts\python.exe'

if ((Test-Path -LiteralPath $houseCStage) -or (Test-Path -LiteralPath $houseCModule)) {
    throw 'The staging directory or connector module already exists. Review it before proceeding.'
}
foreach ($houseCName in @('tb_gateway.json', 'serial.json', 'logs.json', 'list.json')) {
    if (-not (Test-Path -LiteralPath (Join-Path $houseCLocal $houseCName) -PathType Leaf)) {
        throw "Missing local configuration file $houseCName"
    }
}
if (-not (Test-Path -LiteralPath (Join-Path $houseCExt 'json_line_converter.py') -PathType Leaf)) {
    throw 'The existing serial JSON-line converter is missing.'
}

$houseCCfg = Get-Content -LiteralPath (Join-Path $houseCLocal 'tb_gateway.json') -Raw | ConvertFrom-Json
$houseCSerialCfg = Get-Content -LiteralPath (Join-Path $houseCLocal 'serial.json') -Raw | ConvertFrom-Json
$houseCEntry = @($houseCCfg.connectors | Where-Object {
    $_.type -eq 'serial' -and $_.class -eq 'SerialConnector' -and $_.configuration -eq 'serial.json'
})
if (@($houseCCfg.connectors).Count -ne 1 -or $houseCEntry.Count -ne 1 -or
    $houseCCfg.thingsboard.remoteConfiguration -ne $false -or
    @($houseCSerialCfg.devices).Count -ne 1 -or $houseCSerialCfg.devices[0].name -ne 'house-c-consumer' -or
    $houseCSerialCfg.devices[0].port -notmatch '^COM[1-9][0-9]*$') {
    throw 'The baseline must contain the House C device on its assigned Windows COM port.'
}

$houseCBackup = Join-Path $houseCStage 'backup'
New-Item -ItemType Directory -Path $houseCStage | Out-Null
New-Item -ItemType Directory -Path $houseCBackup, (Join-Path $houseCStage 'logs') | Out-Null
foreach ($houseCName in @('tb_gateway.json', 'serial.json', 'logs.json', 'list.json')) {
    Copy-Item -LiteralPath (Join-Path $houseCLocal $houseCName) -Destination $houseCBackup
}
foreach ($houseCName in @('serial.json', 'logs.json', 'list.json')) {
    Copy-Item -LiteralPath (Join-Path $houseCBackup $houseCName) -Destination $houseCStage
}
$houseCEntry[0].class = 'HouseCSerialConnector'
$houseCStageMain = Join-Path $houseCStage 'tb_gateway.json'
[IO.File]::WriteAllText($houseCStageMain, ($houseCCfg | ConvertTo-Json -Depth 100), [Text.UTF8Encoding]::new($false))
Copy-Item -LiteralPath (Join-Path $houseCGateway 'house_c_serial_connector.py') -Destination $houseCModule
(Get-FileHash -LiteralPath $houseCModule).Hash | Set-Content -LiteralPath (Join-Path $houseCStage 'module.sha256')
& $houseCPython -B -c 'from thingsboard_gateway.tb_utility.tb_loader import TBModuleLoader; assert isinstance(TBModuleLoader.import_module("serial", "HouseCSerialConnector"), type)'
if ($LASTEXITCODE -ne 0) { throw 'Connector import failed. Follow the rollback procedure before starting the gateway.' }
```

The smoke check loads the class only. The staged config keeps the gateway device and access token, the existing connector name and ID, and the House C serial settings. Gateway learns the device from telemetry in the staged directory.

## Gateway startup after approval

Run from the repository root in the foreground. Stop the new gateway with **Ctrl+C** in this console and wait for `worker_stopped` before using the configured port elsewhere.

```powershell
$ErrorActionPreference = 'Stop'
$houseCLocal = (Resolve-Path -LiteralPath '.\house-c\gateway\local').Path
$houseCStage = Join-Path $houseCLocal 'reliable-config'
$houseCOldConfig = $env:TB_GW_CONFIG_DIR
$houseCOldLogs = $env:TB_GW_LOGS_PATH
Push-Location -LiteralPath $houseCStage
try {
    $env:TB_GW_CONFIG_DIR = $houseCStage
    $env:TB_GW_LOGS_PATH = Join-Path $houseCStage 'logs'
    & (Join-Path $houseCLocal '.venv\Scripts\thingsboard-gateway.exe')
} finally {
    $env:TB_GW_CONFIG_DIR = $houseCOldConfig
    $env:TB_GW_LOGS_PATH = $houseCOldLogs
    Pop-Location
}
```

In another PowerShell at the repository root, inspect the dedicated log after the gateway starts.

```powershell
Get-Content -LiteralPath '.\house-c\gateway\local\reliable-config\logs\house_c_serial_reliable_connector.log' -Tail 40 -Wait
```

## Live validation

1. Keep Serial Monitor closed. Check for one `worker_started` event and one successful `port_open` on the configured port. Wait for `rpc_ready` and fresh House C telemetry. Record the connection ID and distinguish any `firmware_initializing` event from normal telemetry.
2. With the vehicle away and simulation disarmed, select V2H and wait for telemetry to confirm it. Reset once, then check for `write_complete` with `requested=43 written=43`. Verify fresh `simulation_status=ready`, SOC 90%, 45 Wh stored, zero EV transfer, and applied command status.
3. Perform Start, vehicle arrival, Pause, Resume, Stop, and vehicle departure in order, waiting for fresh telemetry after each. Switch to H2V while disarmed, Reset, and exercise both H2V charging controls. When comparing the debug terminal and dashboard, record the serial write and the firmware outcome separately.
4. In an approved bench disconnect/reconnect test, break the USB connection and send a command while offline or initializing. Verify an error or timeout, a closed handle, backed-off open attempts, and a new connection ID when the port returns. Verify that no writes occur until valid telemetry qualifies the connection and that the earlier command is never replayed. Send a new command and verify its firmware outcome.
5. Stop the gateway cleanly. Verify `port_closed` and `worker_stopped` before opening Serial Monitor or starting the previous gateway.

## Rollback

Stop the House C gateway in its console first. From the repository root, remove only the installed module if it matches the recorded install hash. The original config, converter and connector remain available.

```powershell
$ErrorActionPreference = 'Stop'
$houseCLocal = (Resolve-Path -LiteralPath '.\house-c\gateway\local').Path
$houseCStage = Join-Path $houseCLocal 'reliable-config'
$houseCModule = Join-Path $houseCLocal '.venv\Lib\site-packages\thingsboard_gateway\extensions\serial\house_c_serial_connector.py'
if (Test-Path -LiteralPath $houseCModule -PathType Leaf) {
    $houseCExpected = (Get-Content -LiteralPath (Join-Path $houseCStage 'module.sha256') -Raw).Trim()
    if ((Get-FileHash -LiteralPath $houseCModule).Hash -ne $houseCExpected) {
        throw 'The installed module changed since activation. Review it before removal.'
    }
    Remove-Item -LiteralPath $houseCModule
}
```

Keep the staged config backups and logs private for inspection. If approved to restart the previous gateway, use its original config directory and process environment.

```powershell
$houseCLocal = (Resolve-Path -LiteralPath '.\house-c\gateway\local').Path
$houseCOldConfig = $env:TB_GW_CONFIG_DIR
Push-Location -LiteralPath $houseCLocal
try {
    $env:TB_GW_CONFIG_DIR = $houseCLocal
    & .\.venv\Scripts\thingsboard-gateway.exe
} finally {
    $env:TB_GW_CONFIG_DIR = $houseCOldConfig
    Pop-Location
}
```
