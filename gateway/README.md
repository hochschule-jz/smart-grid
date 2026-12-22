# Gateway

ThingsBoard IoT Gateway setup that each of us runs natively on our own laptop:
Arduino --USB serial 9600 baud, one JSON line--> gateway --MQTT `100.89.213.30:1883`--> ThingsBoard.

| File | Purpose |
|---|---|
| `tb_gateway.example.json` | Main gateway config: server, port, token, connector list |
| `serial.example.json` | Serial connector: port, baud rate, device name, RPC methods |
| `extensions/serial/json_line_converter.py` | Converters: JSON line to telemetry, RPC to JSON line |

Tested with `thingsboard-gateway` 3.8.7. Since 3.x the main config is JSON (`tb_gateway.json`); YAML is deprecated.
The serial connector is the gateway's own `SerialConnector` extension, used with our two converters.

You change three values: the **token**, the **serial port** and the **device name**.
Everything else (RPC methods for all houses, 9600 baud) is already in the templates.

## 1. Install (once)

Requires Python 3.10+, Tailscale connected, and the HM-10 Bluetooth module unplugged (it shares TX/RX with USB).
Run from the repo root.

Windows (PowerShell):

```powershell
python -m venv .venv
.venv\Scripts\python -m pip install thingsboard-gateway
Copy-Item gateway\extensions\serial\json_line_converter.py .venv\Lib\site-packages\thingsboard_gateway\extensions\serial\
```

macOS:

```bash
python3 -m venv .venv
.venv/bin/python -m pip install thingsboard-gateway
cp gateway/extensions/serial/json_line_converter.py .venv/lib/python3.*/site-packages/thingsboard_gateway/extensions/serial/
```

## 2. Local config (never committed)

The real config lives in `house-x/gateway/local/`, which `.gitignore` blocks. Start from the gateway's default
config folder (it brings `logs.json` and friends), then put our two files on top. Example for house A:

Windows:

```powershell
Copy-Item -Recurse .venv\Lib\site-packages\thingsboard_gateway\config house-a\gateway\local
Copy-Item gateway\tb_gateway.example.json house-a\gateway\local\tb_gateway.json
Copy-Item gateway\serial.example.json house-a\gateway\local\serial.json
```

macOS:

```bash
cp -R .venv/lib/python3.*/site-packages/thingsboard_gateway/config house-a/gateway/local
cp gateway/tb_gateway.example.json house-a/gateway/local/tb_gateway.json
cp gateway/serial.example.json house-a/gateway/local/serial.json
```

Then edit the two local files:

1. `tb_gateway.json`: replace `YOUR_GATEWAY_TOKEN` with your gateway's token
   (ThingsBoard > **Entities > Devices** > `gateway-a/b/c` > **Copy access token**).
2. `serial.json`: set `"name"` to your device (`house-a-producer`, `house-b-storage`, `house-c-consumer`)
   and `"port"` to your Arduino's port (below).

Also commit a filled-in copy without the token as `house-x/gateway/tb_gateway.example.json` and `serial.example.json`.

## 3. Find the serial port

- Windows: Device Manager > **Ports (COM & LPT)**, e.g. `COM3`, or run `arduino-cli board list`.
- macOS: `ls /dev/cu.usb*`, e.g. `/dev/cu.usbserial-110`.

Close the Arduino Serial Monitor first: only one program can open the port.

## 4. Start

**Plug in the house first, then start the gateway.** If the USB cable was unplugged while the gateway ran, stop the
gateway and start it again. Otherwise telemetry comes back but commands no longer reach the house (see Troubleshooting).

Start it from the local folder; logs and runtime files stay there.

Windows:

```powershell
cd house-a\gateway\local
$env:TB_GW_CONFIG_DIR = (Get-Location).Path
..\..\..\.venv\Scripts\thingsboard-gateway
```

macOS:

```bash
cd house-a/gateway/local
TB_GW_CONFIG_DIR="$PWD" ../../../.venv/bin/thingsboard-gateway
```

`arduino_serial.log` in the same folder should say `Connected to device house-a-producer`. Stop with Ctrl+C.

## 5. Check in ThingsBoard

1. `http://100.89.213.30:8090` > **Entities > Devices**: your gateway shows as active and your house device
   (e.g. `house-a-producer`) appears, created by the gateway on the first message.
2. Open the house device > **Latest telemetry**: values update every 5 s.
3. RPC: on a dashboard, add the **RPC debug terminal** widget (Control widgets) for your house device and type
   e.g. `setMode charge`. The Arduino receives `{"method":"setMode","params":"charge"}` and sends fresh telemetry.

## Troubleshooting

- No device in ThingsBoard: check the token, Tailscale, and that `tb_gateway.json` is in the folder you started from.
- `Failed to connect to device`: wrong port, or the Serial Monitor or another gateway holds it.
- Telemetry arrives but the house ignores commands, and the log shows `PermissionError ... COM3`: the Arduino was
  plugged in after the gateway started. The serial connector (3.8.7) then reads on a new connection but still sends
  commands to the old one, without reporting an error to ThingsBoard. Stop the gateway and start it again.
- `PermissionError ... COM3` after editing `serial.json` while running: the hot reload keeps the old port open.
  Stop the gateway and start it again after config changes.
- `skipped line that is not JSON` in the log: the sketch printed something that is not JSON. Debug lines must start with `#`.
