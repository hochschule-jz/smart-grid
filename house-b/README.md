# House B: Storage (Julian)

Virtual battery: state of charge, charging and discharging; the LCD shows the level, LEDs show the mode,
button 1 switches the mode.

- ThingsBoard device: `house-b-storage`, via gateway `gateway-b`
- Sends every 5 s and on every mode change: `{"soc":73.5,"charge_w":10,"discharge_w":0,"mode":"charge"}`
  (`soc` in percent, powers in watts, `mode` is `charge`, `discharge` or `idle`)
- Receives RPC `setMode` with params `"charge"`, `"discharge"` or `"idle"`, as the line
  `{"method":"setMode","params":"charge"}`; answers with a fresh telemetry line

## Sketch

`sketch/house_b_storage/house_b_storage.ino`, board Arduino Uno (`arduino:avr:uno`), 9600 baud.

| Part | Pin | Behaviour |
|---|---|---|
| LCD1602 (I2C, 0x27 or 0x3F) | SDA/SCL | Line 1: SOC, line 2: mode and power |
| Button 1 | D4 | Cycles idle > charge > discharge |
| Yellow LED | D5 | On while charging |
| White LED | D13 | On while discharging |

Battery model (constants at the top of the sketch): 50 Wh capacity, 10 W charge, 8 W discharge, simulated time
60x faster than real time, so a full charge takes about 5 minutes. SOC is clamped to 0..100 % and the mode
falls back to idle at the limits.

Libraries (Arduino Library Manager):

- `LiquidCrystal I2C` by Frank de Brabander, 1.1.2
- `ArduinoJson` by Benoit Blanchon, 7.x (tested with 7.4.2)

Upload (unplug the HM-10 Bluetooth module first, it blocks the upload):

```powershell
arduino-cli lib install "LiquidCrystal I2C" ArduinoJson
arduino-cli compile --upload -p COM3 --fqbn arduino:avr:uno house-b/sketch/house_b_storage
```

## Gateway

`gateway/tb_gateway.example.json` and `gateway/serial.example.json` are the House B configs without the token.
Setup and start: see [../gateway/README.md](../gateway/README.md); the real config is in `gateway/local/` (ignored).
