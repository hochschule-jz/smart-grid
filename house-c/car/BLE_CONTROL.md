# EV BLE control

The autonomous build starts in `IDLE` with both banks off. A remote operator sends commands to the Keyestudio DX-BT24, which bridges BLE and the Uno hardware UART on D0/RX and D1/TX at 9600 baud, 8N1. The verified module address is `48:87:2D:C6:E0:6D`. Use service `0000ffe0-0000-1000-8000-00805f9b34fb` and characteristic `0000ffe1-0000-1000-8000-00805f9b34fb` for both notifications and writes with response. FFE2 is a separate write characteristic. [Keyestudio BT24 wiring and serial settings](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_07_Bluetooth_Remote_Control.html) · [Bleak client API](https://bleak.readthedocs.io/en/latest/api/client.html)

## Wire protocol

Send one uppercase ASCII command per line with LF or CRLF. Each line is limited to 12 bytes before LF. The Arduino accepts fragments across reads. An oversized line, a line containing illegal bytes, or a partial line idle for 500 ms is discarded through the next LF. Empty lines are ignored.

| Command | Behavior |
|---|---|
| `START` | Accepts only from `IDLE`. Enables the existing 2-second stabilization and 200 ms tracking qualification. Starts the heartbeat timer. |
| `STOP` | Cuts both motor banks when the command completes and cancels driving or turning. Latches `STOPPED` unless `LINK_LOST` was already latched. |
| `RESET` | Cuts both banks, clears the navigation and control latch, and returns to `IDLE`. |
| `STATUS` | Requests an immediate telemetry frame. |
| `HEARTBEAT` | Renews an active run only. Acknowledgements received while idle or latched do not enable motion. |

The verifier and gateway connector send `HEARTBEAT\n` every **400 ms** while controlling an active session. At **2 seconds** without an accepted heartbeat, the firmware cuts the banks, cancels navigation, and latches `LINK_LOST`. A late heartbeat or a reconnected link cannot clear the latch. A terminal navigation error, parking stop, link loss, or operator stop requires `RESET` and a fresh `START`.

The Arduino sends LF-delimited JSON. Acknowledgements expose `cmd`, `ok`, and `code`. Telemetry exposes `state`, the normalized `line` bit mask, signed `left` and `right` motor efforts, and a `reason`. It is sent at startup, every five seconds, on changes of state, and on `STATUS`.

```json
{"type":"ack","cmd":"START","ok":true,"code":"accepted"}
{"type":"telemetry","state":"DRIVING","line":2,"left":200,"right":200,"reason":"none"}
```

Serial work is bounded and motor stops take priority over replies. Saturated output can drop excess acknowledgements and coalesce state reports to the latest snapshot. Serialize writes and keep at most one outstanding acknowledgement per command name. Cache fragments by connection, and never retry a `START` automatically after a timeout or reconnect.

## Gateway 3.8.7 compatibility

The local `gateway-c` virtual environment has ThingsBoard Gateway **3.8.7** and Bleak **3.1.0**. The stock connector is insufficient for this protocol as installed.

| Area | Installed connector behavior |
|---|---|
| BLE characteristic access | Uses Bleak GATT read, write and notify methods. For configured WRITE RPCs it encodes the supplied value as UTF-8 without adding LF, writes with `response=True`, and returns a GATT transport result. `Ok` is separate from the Arduino ACK. |
| Notification callback | `connectors/ble/device.py:156` compares the callback sender directly to an integer handle. Bleak 3.1.0 passes a characteristic object. The callback needs its `.handle`. The current subscription list is also retained across reconnects. |
| UART framing | A notification can contain a partial line or several lines. The bundled converters process packet bytes, and `ble_connector.py:253` creates a converter for every queued packet. This does not provide per-connection LF reassembly. |
| Heartbeat | `device.py:127` and `:178` poll reads and notification subscriptions. Writes are driven by RPCs or attribute changes. The stock connector has no periodic heartbeat writer. |

The [House C EV BLE connector](../gateway/EV_BLE_CONNECTOR.md) runs alongside the serial connector in the existing **`gateway-c`** process. It publishes **`ev-car`** telemetry and maps ThingsBoard device RPCs to acknowledged Arduino commands. The runbook covers staging, activation, live validation, and rollback.

## Upload and direct Bluetooth verification

Run the upload command only when ready to flash the car. Turn off battery power, unplug the BT24, lift the wheels, and close Serial Monitor. Run this from the repository root and select the car's CP2102 COM port. Reconnect BT24 with power off, disconnect USB, then switch on battery power. [Keyestudio upload note](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/2.%20Product%20installation/2.%20Product%20installation.html#part-8)

```powershell
$carCli = (Get-Command arduino-cli -ErrorAction SilentlyContinue).Source
if (-not $carCli) {
    $carCli = Join-Path $env:LOCALAPPDATA 'Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe'
}
$carPort = Read-Host "Enter the EV car's CP2102 COM port"
& $carCli compile --upload --port $carPort --fqbn arduino:avr:uno house-c/car/ev_car
```

Close other BLE clients connected to the EV. The default probe sends only `STATUS`, including a split write, and prints reconstructed JSON. Verify `IDLE` with zero motor effort after power-on.

```powershell
& .\house-c\gateway\local\.venv\Scripts\python.exe -B house-c/car/verify_ev_ble.py --address 48:87:2D:C6:E0:6D
```

For the optional motor exercise, keep all wheels lifted and hold a fixed centered line under the sensors at normal ride height. The script confirms `RESET` and waits up to 10 seconds for a valid sensor pattern before sending `START` once. It sends heartbeats every 400 ms while waiting up to 12 seconds for `DRIVING` and continues through verification of `STOP` and the final `RESET`. It checks fresh telemetry for zero motor effort after both commands. If the exercise fails, it attempts `STOP` before disconnecting.

```powershell
& .\house-c\gateway\local\.venv\Scripts\python.exe -B house-c/car/verify_ev_ble.py --address 48:87:2D:C6:E0:6D --exercise
```
