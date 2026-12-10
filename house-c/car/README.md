# House C EV car

The Keyestudio KS0559 follows a prepared track. The autonomous build powers on idle and requires a BT24 `START` command and a continuing heartbeat. Vehicle motion runs locally. The firmware includes line-marker parking and a timed 180-degree pivot. Both still require physical calibration and validation on the final track. Confirm arrival in ThingsBoard after observing the vehicle stationary in the bay, and confirm departure when it leaves. [BLE command protocol and verification](BLE_CONTROL.md) · [House C dashboard controls](../README.md#controls-and-confirmation)

## Hardware and configuration

| Component | Connection |
|---|---|
| Keyestudio V4.0 controller | Arduino Uno-compatible ATmega328P, 5 V logic, CP2102 USB serial at 9600 baud |
| DRV8833 left motor bank | `B` and `B1`, direction **D2**, PWM **D5** |
| DRV8833 right motor bank | `A` and `A1`, direction **D4**, PWM **D6** |
| Three-channel digital line sensor | Left `S1` → **D11**, middle `S2` → **D7**, right `S3` → **D8**, plus VCC and GND |
| Motor power | 6–9 V DC at the shield's `BAT` connector, controlled by its power switch |

Keyestudio's motor tutorial text repeats D6. The pin table and both Arduino sketches assign D5 to the left bank and D6 to the right bank. Forward drive uses direction HIGH and PWM `255 - effort`. Reverse uses direction LOW and PWM equal to the effort magnitude. Straight driving sets D2 and D4 HIGH and D5 and D6 to PWM 55, matching the successful [standalone motor test](motor_power_test/motor_power_test.ino). The stop setting drives direction and PWM LOW on both banks. [Keyestudio motor and reverse-drive examples](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_08_Motor_Driving_and_Speed_Control.html#test-code)

The [navigation configuration](ev_car/navigation.h) sets sampling, dwell times and driving efforts. Sampling defaults to 10 ms and accepts 5–20 ms. Parking confirmation accepts 30–200 ms and must span at least two sample periods. Motor efforts use the 0–255 scale. Start low and adjust in small increments until both sides move reliably on the actual surface. The [sketch](ev_car/ev_car.ino) sets the bench timing and the sensor polarity mask. Bit 2 represents left, bit 1 middle, and bit 0 right. A set bit means the channel reads HIGH on dark material. The default `0b111` follows Keyestudio's documented polarity. [Sensor tutorial](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_03_Line_Tracking_Sensor.html)

Physical motor testing rotated all four wheels at effort 200 (PWM 55). At the previous effort 80 (PWM 175), the motors buzzed or twitched. The autonomous defaults now use the following initial calibration.

| Maneuver | Effort | PWM at direction HIGH |
|---|---:|---:|
| Straight, both banks | 200 | 55 |
| Soft turn, inside bank | 170 | 85 |
| Sharp turn, inside bank | 140 | 115 |
| Parking marker confirmation, both banks | 150 | 105 |

Forward starts have been validated on the physical car. Check both steering corrections and parking coast distance on the final track across the expected battery range.

## Driving states

| State | Behavior |
|---|---|
| **IDLE** | On power-on or after a remote `RESET`, keep both banks off until an explicit `START`. |
| **READY** | After `START`, motors stay off for 2 seconds of sensor stabilization, then until the same valid tracking pattern holds for 200 ms. Changing the pattern restarts the dwell. The first drive command uses the qualified pattern. |
| **DRIVING** | `010` drives straight. `100` and `110` correct left by slowing the left side. `001` and `011` correct right by slowing the right side. A blank sample (`000`) cuts both motor outputs immediately and starts recovery. Ambiguous `101` and an unqualified `111` still latch **ERROR**. |
| **RECOVERING** | Both motor channels stay off. Resume with the appropriate steering when the same valid tracking pattern has held for 30 ms by the 200 ms deadline. Further blank readings or changes in the candidate pattern do not extend the window. If reacquisition fails, latch **ERROR**. A new centered approach must qualify before parking. |
| **TURNING** | Marker confirmation requires at least 250 ms of centered driving before `111` and 80 ms of continuous `111` at the parking effort. Both banks stop for 100 ms after confirmation. The turn then drives the left bank forward and the right bank in reverse for `rotationMs`. Sensor patterns are ignored during the maneuver. |
| **PARKED** | Both banks stop at the rotation deadline and remain off until reset. |
| **ERROR** | Both motor channels remain off. From **ERROR**, **PARKED**, **STOPPED**, or **LINK_LOST**, send `RESET` and then a separate `START` to run again. |

The onboard LED slowly blinks in **READY**, stays off in **DRIVING**, blinks at twice the READY rate in **TURNING**, stays on in **PARKED**, and blinks quickly in **RECOVERING** and **ERROR**. A sample gap longer than three periods during driving, recovery, or turning cuts power to both motor banks and latches **ERROR**. The turn deadline is checked on every loop pass, including between navigation samples.

## Build and later upload

Install the Arduino AVR Boards core if it is missing. From the repository root, build the selected variant using Arduino CLI. The default build accepts the BLE UART control protocol. The bench build responds to wired serial, and the USB and battery diagnostic builds simulate navigation without driving the motors.

```powershell
$carCli = (Get-Command arduino-cli -ErrorAction SilentlyContinue).Source
if (-not $carCli) {
    $carCli = Join-Path $env:LOCALAPPDATA 'Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe'
}
& $carCli compile --fqbn arduino:avr:uno house-c/car/ev_car
& $carCli compile --fqbn arduino:avr:uno --build-property 'compiler.cpp.extra_flags=-DEV_BENCH_TEST=1' house-c/car/ev_car
& $carCli compile --fqbn arduino:avr:uno --build-property 'compiler.cpp.extra_flags=-DEV_DIAGNOSTIC=1' house-c/car/ev_car
& $carCli compile --fqbn arduino:avr:uno --build-property 'compiler.cpp.extra_flags=-DEV_BATTERY_DIAGNOSTIC=1' house-c/car/ev_car
```

For a later approved upload, turn off battery power, unplug the shield's Bluetooth module, and connect a USB data cable. Identify the **car's** CP2102 COM port by unplugging and reconnecting its USB cable. In Arduino IDE select **Arduino Uno**, then select that port. If Windows does not enumerate the port, check the Silicon Labs CP210x virtual COM port driver. Keep the wheels clear for the first boot. [Keyestudio assembly and upload note](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/2.%20Product%20installation/2.%20Product%20installation.html#part-8) · [Arduino board and port selection](https://support.arduino.cc/hc/en-us/articles/4406856349970-Select-board-and-port-in-Arduino-IDE) · [CP210x driver](https://www.silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers?tab=downloads)

To upload with Arduino CLI, close Serial Monitor and replace `COMx` with the car's verified port.

```powershell
$carPort = 'COMx'
```

For bench calibration, upload the bench variant.

```powershell
& $carCli compile --upload --port $carPort --fqbn arduino:avr:uno --build-property 'compiler.cpp.extra_flags=-DEV_BENCH_TEST=1' house-c/car/ev_car
```

After calibration, upload the autonomous variant for track tests.

```powershell
& $carCli compile --upload --port $carPort --fqbn arduino:avr:uno house-c/car/ev_car
```

## Diagnose autonomous startup

`EV_DIAGNOSTIC=1` runs the same navigation logic and keeps D2, D4, D5, and D6 LOW. The PWM fields show the values the autonomous build would use. Diagnostic and bench modes are mutually exclusive. The diagnostic build sends a line at 9600 baud every 200 ms under normal serial operation. If transmission falls behind, the firmware skips a report and continues sampling.

For a later upload, place the car on a stand with its battery switch off and Bluetooth module removed. Connect only the car's USB data cable and close any other monitor on its port. In PowerShell from the repository root, enter the car's CP2102 COM port when prompted. Press **Ctrl+C** to exit the monitor. [Arduino CLI monitor settings](https://arduino.github.io/arduino-cli/dev/FAQ/)

```powershell
$carCli = (Get-Command arduino-cli -ErrorAction SilentlyContinue).Source
if (-not $carCli) {
    $carCli = Join-Path $env:LOCALAPPDATA 'Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe'
}
$carPort = Read-Host "Enter the EV car's CP2102 COM port"
& $carCli compile --upload --port $carPort --fqbn arduino:avr:uno --build-property 'compiler.cpp.extra_flags=-DEV_DIAGNOSTIC=1' house-c/car/ev_car
if ($LASTEXITCODE -eq 0) {
    & $carCli monitor --port $carPort --fqbn arduino:avr:uno --config baudrate=9600 --timestamp
}
```

```text
raw=010 norm=010 state=DRIVING phase=Complete dwell_ms=0 effort=200,200 pwm=55,55 reason=diagnostic_outputs_off outputs=off
```

- **Stabilizing.** `sensor_stabilizing` is the 2-second motor-off interval. Readings are visible during this interval.
- **TrackingDwell.** `await_tracking_pattern` means the latest sample is outside the five valid tracking patterns. `tracking_dwell` counts down while the same valid pattern holds. A pattern change resets the 200 ms dwell.
- **DRIVING.** The controller has authorized motion. Default straight effort is 200 on both sides, equivalent to PWM 55 as used by the [motor-power sketch](motor_power_test/motor_power_test.ino). The diagnostic build keeps the motor outputs off while reporting the requested values.
- **RECOVERING.** The reason is `reacquiring_line`, effort stays at zero, and `dwell_ms` shows the remaining time before the recovery deadline.
- **TURNING.** `turn_settling` shows the motor-off pause. Once the turn starts, the signed effort fields show left forward and right reverse. With the default settings the trace shows `effort=200,-200 pwm=55,200` and the remaining turn time in `dwell_ms`.
- **ERROR or PARKED.** The trace reports zero requested effort and PWM. In `ERROR`, the reason stays latched even if the latest sensor pattern changes, so use it to identify the original stop.

## Diagnose battery-only startup

The `EV_BATTERY_DIAGNOSTIC=1` build executes the existing navigation logic with all four motor pins held LOW. It uses the controller's **onboard D13 LED**. Keyestudio documents D13 on the V4.0 controller supplied with the KS0559 and identifies that LED separately from the power, RX, and TX indicators. The build runs without a USB or serial connection. [KS0559 controller specification](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/1.%20Product%20introduction/1.%20Product%20introduction.html#development-board) · [Keyestudio V4.0 LED identification](https://docs.keyestudio.com/projects/KS0497/en/latest/docs/KS0497.html#pin-interfaces)

| D13 indication | Meaning |
|---|---|
| 1 short flash | Waiting for sensor stabilization |
| 2 short flashes | Waiting for a stable tracking pattern |
| 3 short flashes | Turning before parking |
| Solid | Navigation requested drive |
| 4 short flashes | Line lost and recovery expired |
| 5 short flashes | Parking detected |
| 6 short flashes | Sampling timeout |
| 7 short flashes | Other navigation error, such as an ambiguous line or an unqualified marker |

Flashes repeat in groups with a pause. After any drive request, each stop or parking group is preceded by a **1.2-second solid light** and a half-second pause. This preserves the drive indication even if the next sample stops the car or the observer arrives late. The navigation stop takes effect immediately.

1. For a later upload, use the same car port and PowerShell variables as in [Build and later upload](#build-and-later-upload). Keep the battery switch off and wheels lifted during the upload.

   ```powershell
   & $carCli compile --upload --port $carPort --fqbn arduino:avr:uno --build-property 'compiler.cpp.extra_flags=-DEV_BATTERY_DIAGNOSTIC=1' house-c/car/ev_car
   ```

2. Disconnect USB. Keep all four wheels clear and hold a centered line at normal sensor ride height before turning on the battery switch. After the bootloader, expect the stabilization indication and then solid D13 once the line has qualified. All wheels should remain still.
3. If the two-flash group persists, check the battery-powered sensor readings, sensor height, trim, and connector. Keyestudio specifies 6–9 V at the shield's drive input and 5 V logic. If D13 never shows a pattern on battery, check the pack, `BAT` connector, and DIP switch. [KS0559 power path](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_08_Motor_Driving_and_Speed_Control.html) · [Keyestudio sensor polarity and sensitivity](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_03_Line_Tracking_Sensor.html)
4. After solid D13, slide the line away for more than 200 ms. Expect the repeating solid prefix followed by four flashes. On a separate run, hold the centered line for at least 250 ms after driving is indicated, then cover all three sensors with a dark marker. Expect the turning flashes and then the solid prefix followed by five flashes. If a six-flash code occurs, record it as a sampling timeout.
5. If battery-only diagnosis reaches solid D13 but the standard autonomous build still stays silent, compare the battery input and logic supply during a powered start with the car secured. This LED build draws no motor current, and the standalone [motor-power sketch](motor_power_test/motor_power_test.ino) tests the two banks sequentially. Neither observation verifies the supply during a simultaneous loaded start.

## Bench calibration and motor direction

1. Secure the chassis on a stand with **all four wheels lifted**. Keep the shield's battery switch off for USB calibration. Open the car's Serial Monitor at 9600 baud with **New Line** or **Both NL & CR**. The bench build starts with both motors disabled. It reports raw readings followed by the normalized LMR pattern, for example `L=1 M=0 R=1 pattern=101` with the default polarity.
2. Position the eventual track surface at the normal sensor ride height. Check each channel over the actual light surface and matte black tape in the lighting used for the demo. Adjust the tracking module's trim potentiometer(s) until each reading is stable over both surfaces. Move tape under one sensor at a time to verify left, middle, and right. Adjust the polarity mask if any channel is inverted, rebuild the bench variant, then verify `000` on blank light material, `010` on the centered track, and `111` across the marker. [Keyestudio sensor calibration](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_03_Line_Tracking_Sensor.html)
3. Check bench controls with the motor supply off. Send `LEFT` alone and expect no activation. Send `ARM`, wait more than three seconds, then send `RIGHT` and verify the arm expired. A fresh `ARM` followed by `LEFT` or `RIGHT` within three seconds permits one forward pulse of up to 250 ms on that side. The onboard LED lights during the pulse, which stops automatically and consumes the arm. `STOP` cancels the arm or pulse. Use `SPEED 70` to set the default effort, or another integer from 1 to 100 while stopped. Commands are uppercase, one per line.
4. For powered serial tests, use a 6–9 V battery pack at `BAT`. Verify that the exact board and shield combination supports simultaneous USB and battery power before connecting both. With four wheels still lifted, arm a single `LEFT` pulse and verify only the left wheels turn forward. Repeat for `RIGHT`. Check the pulse stops on its own and that a second side command needs a new arm. If a motor in a pair runs backward, power off and correct its polarity jumpers before repeating. The shield uses battery power for the motors. [Keyestudio motor and power wiring](https://docs.keyestudio.com/projects/KS0559/en/latest/docs/4.%20Arduino/Project_08_Motor_Driving_and_Speed_Control.html)
5. Use battery power alone and BT24 control for the autonomous lifted-wheel check. Send `START` with periodic heartbeats while holding a centered line through stabilization and the tracking dwell. Present `010`, `110`, and `011` to verify forward rotation and the slower inside bank. Present `000` and verify both sides stop. Switch off battery power before moving wiring or removing the stand.

## Track and parking validation

1. Lay a narrow matte black line on a flat light surface in a clear, contained area. Use gentle curves and keep intersections off the route. Add a transverse dark parking band on a straight approach. The band must cover all three sensors at the largest expected lateral offset. Leave clear runout beyond the band.
2. Run the autonomous build on battery power with USB disconnected. Put the car on the centered line and verify it stays idle until `START`. Keep sending heartbeats through stabilization, tracking, and the maneuver. With the wheels lifted, repeat from an offset that gives a valid steering pattern and check that the first command corrects toward the line.
3. Take away the line and verify that drive cuts immediately. On a lifted-wheel test, reintroduce a stable line before the 200 ms deadline and verify the wheels resume only after the 30 ms confirmation. Repeat with the line absent beyond the deadline and verify **ERROR** stays latched when it returns. Also verify the hard stops for ambiguous and unqualified marker readings. Send `RESET` and a fresh `START` with the car positioned on the line to try again.
4. Test a brief dark patch on a centered section and verify it does not trigger a turn. Calibrate the real band and rotation using the procedure below. Only confirm vehicle arrival in ThingsBoard after observing the car stationary in **PARKED**.

The three line sensors measure contrast. A broad dark surface or loss of reflection can resemble the marker, and the stock setup has no independent way to certify the bay. Calibrate on the actual course and keep away from exposed edges. Motor effort is open-loop, so battery level, traction and motor mismatch affect turning and stopping distance.

### Calibrate the 180-degree turn

1. Start with `rotationEffort = 200` and `rotationMs = 600` in [navigation.h](ev_car/navigation.h). These are initial settings. The powered turn has a hard configuration limit of 2,000 ms. The firmware runs a timed turn with no heading feedback.
2. With all four wheels lifted and clear, run the autonomous build on battery power. Maintain heartbeats after `START`. Present a centered line through startup, continue the centered approach, then cover all three sensors. Verify that both banks stop before the pivot. During the pivot, verify the left bank rotates forward and the right bank reverses. Verify both banks stop at the deadline and remain stopped when you present a centered line again.
3. Use a flat, clear test area with space for the car's full swept footprint and coast. Mark the intended arrival position and directions 180 degrees apart. On the real track surface, record where the car settles after each turn. Repeat with the same battery and approach angle before changing a setting.
4. Adjust `rotationMs` in 25–50 ms steps. Increase the time if the car falls short and decrease it if the car overshoots. If the wheels stall or slip, adjust `rotationEffort` in small increments first, then retune the duration. Rebuild and repeat the [autonomous upload procedure](#build-and-later-upload) after changes.
5. Repeat with the expected battery range and small lateral offsets. Check the final heading after coasting, the swept clearance, and the latched stop on each run.
