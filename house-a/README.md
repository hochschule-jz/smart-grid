# House A: Producer (Max)

Light sensor + flashlight act as a solar panel; production in watts, an LED shows "producing".

- ThingsBoard device: `house-a-producer`, via gateway `gateway-a`
- Sends: `light` (0 to 1023), `production_w`, `led_on` (boolean), `led_mode`
- Receives: `setLed`

## First task — USB telemetry

Open `house-a/` as a PlatformIO project in VS Code. Select **Upload**, then
**Serial Monitor**. The project targets an Arduino Uno on COM5 at 9600 baud.

The [producer sketch](sketch/house_a_producer/house_a_producer.ino) samples the
KS0085 photocell on A1 every 5 seconds and emits one JSON line, for example
`{"light":512,"production_w":5.00,"led_on":true,"led_mode":"auto"}`. The simulated panel scales linearly from
0 W at a raw reading of 0 to 10 W at 1023. Cover the photocell for two readings,
then shine a flashlight on it for two readings. Both values should rise.

## Yellow LED control

Send a one-way ThingsBoard RPC to `house-a-producer` with method `setLed`
and parameter `true` (manual on), `false` (manual off), or `"auto"`. The gateway sends
the command over USB, for example `{"method":"setLed","params":true}`.
On startup and when Auto is selected, the Arduino reads production and switches
D5 on at or above 5 W or off at or below 4 W. Between thresholds it holds its
previous output (initially off). Manual commands override the sensor until
Auto or reset. Each command and each five-second sample reports the actual pin
state in `led_on` and the selected mode in `led_mode` (`auto`, `manual_on`,
or `manual_off`).

## Running the House A gateway on Max's laptop

Plug in USB, connect Tailscale, and close the PlatformIO Serial Monitor. Start
one gateway from PowerShell in the repository root:

```powershell
$gatewayExe = (Resolve-Path .venv\Scripts\thingsboard-gateway.exe).Path
$env:TB_GW_CONFIG_DIR = Join-Path $env:LOCALAPPDATA 'SmartGrid\house-a'
Push-Location $env:TB_GW_CONFIG_DIR
try { & $gatewayExe } finally { Pop-Location }
```

Keep the terminal open during a demo. Ctrl+C stops a foreground gateway.
For a gateway already running in the background, use this from the repository root:

```powershell
$gatewayExe = (Resolve-Path .venv\Scripts\thingsboard-gateway.exe).Path
Get-Process -Name thingsboard-gateway -ErrorAction SilentlyContinue |
  Where-Object Path -eq $gatewayExe |
  ForEach-Object { taskkill /PID $_.Id /T /F }
```

Stop the gateway before uploading firmware or opening the serial monitor on COM5.
Close the monitor before restarting the gateway. Closing the dashboard only closes
the view. With USB power, Auto keeps working locally even when the gateway is stopped.
