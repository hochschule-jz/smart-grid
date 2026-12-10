# House C acceptance and validation record

## Physical checks completed

The operator confirmed the following results before the stable PR preparation.

| Area | Observed on the hardware |
|---|---|
| House C | LCD, LEDs, fan, both manual presence values, and periodic telemetry via the USB serial gateway. V2H, H2V and Auto controls worked in the house simulation. Serial reconnection was exercised. |
| EV drive and sensors | The three line sensors and four motors worked. Effort 200 with forward PWM 55 rotated all four wheels. Autonomous startup and forward driving were physically validated. |
| Direct BLE | BT24 discovery, connection, sensor telemetry, and START, HEARTBEAT, STOP and RESET acknowledgements. The car reached `DRIVING` under remote control. |
| Dashboard and gateway | Start EV, Stop EV, Reset EV and Get Status controlled the physical car from ThingsBoard. Both `house-c-consumer` and `ev-car` published telemetry through `gateway-c`. |

Automatic parking, the final heading after the timed 180-degree pivot, and combined V2H/H2V integration are pending physical acceptance. The operator continues to confirm arrival and departure manually.

## Offline validation

The stable PR check passed the dashboard export check and mocked tests for all eight energy RPCs and four EV RPCs. All 40 Python regressions passed with Python 3.12.10, Gateway 3.8.7, pyserial 3.5 and Bleak 3.1.0. The host energy, navigation and four sketch variants passed 22 test invocations. In Windows PowerShell 5.1, the dashboard update passed twice against a mocked REST API returning UTF-8 bytes with no charset. The title, dashboard ID and customer assignment survived both updates.

Run the dashboard and Python tests from the repository root.

```powershell
node house-c/thingsboard/dashboards/build_house_c_dashboard.mjs --check
node house-c/tests/dashboard_test.mjs
& .\house-c\gateway\local\.venv\Scripts\python.exe -B -m unittest discover -s house-c/tests -p '*_test.py' -v
```

Run the C++ tests from a Visual Studio Developer PowerShell in the repository root.

```powershell
New-Item -ItemType Directory -Force house-c/tests/build | Out-Null
Push-Location house-c/tests/build
try {
    $navigation = '../../car/ev_car/navigation.cpp'
    $hostChecks = @(
        @{ Name='energy'; Files=@('../energy_simulation_test.cpp','../../sketch/house_c_consumer/energy_simulation.cpp'); Flags=@(); Cases=@('') },
        @{ Name='navigation'; Files=@('../ev_navigation_test.cpp',$navigation); Flags=@(); Cases=@('') },
        @{ Name='autonomous'; Files=@('../ev_sketch_test.cpp',$navigation); Flags=@('/I../ev_fakes')
           Cases=@('','steered-start','park','turn-timeout','turn-stop','turn-heartbeat','remote','heartbeat','stationary-sensors') },
        @{ Name='bench'; Files=@('../ev_sketch_test.cpp',$navigation); Flags=@('/I../ev_fakes','/DEV_BENCH_TEST=1'); Cases=@('') },
        @{ Name='usb-diagnostic'; Files=@('../ev_sketch_test.cpp',$navigation); Flags=@('/I../ev_fakes','/DEV_DIAGNOSTIC=1'); Cases=@('','waiting','park') },
        @{ Name='battery-diagnostic'; Files=@('../ev_sketch_test.cpp',$navigation); Flags=@('/I../ev_fakes','/DEV_BATTERY_DIAGNOSTIC=1')
           Cases=@('waiting','driving','recovery','line-lost','park','timeout','other-error') }
    )
    foreach ($check in $hostChecks) {
        $checkArgs = @('/nologo','/EHsc','/std:c++17','/W4','/WX') + $check.Flags + $check.Files + @("/Fe:$($check.Name).exe")
        & cl.exe @checkArgs
        if ($LASTEXITCODE -ne 0) { throw "Host compile failed for $($check.Name)" }
        foreach ($case in $check.Cases) {
            $executable = ".\$($check.Name).exe"
            if ($case) { & $executable $case } else { & $executable }
            if ($LASTEXITCODE -ne 0) { throw "Host test failed for $($check.Name) $case" }
        }
    }
} finally {
    Pop-Location
}
```

The host energy model covers cutoff clipping, energy conservation, Auto thresholds, Pause/Resume/Stop/Reset, presence behavior, override handling, fan demand, and clock wrap. The EV host tests cover navigation, stationary sensor telemetry, line-loss recovery, command parsing, heartbeat expiration, simulated parking and turning, and motor-output gating. The simulated turn tests establish timing and commanded directions.

### Uno compilation

Arduino CLI 1.5.1 and Arduino AVR Boards 1.8.8 compiled all retained firmware variants for Uno. Flash and static SRAM limits were 32,256 and 2,048 bytes, respectively. Use the [house build command](../README.md#hardware-and-build-prerequisites) and the [EV build commands](../car/README.md#build-and-later-upload) to repeat the checks. Set the listed build flags through `--build-property 'compiler.cpp.extra_flags=...'`.

| Build | Flags | Flash bytes | Static SRAM bytes |
|---|---|---:|---:|
| House C default | Default | 14,850 | 1,450 |
| House C with buzzer | `-DHOUSE_C_ENABLE_BUZZER=1` | 15,962 | 1,469 |
| House C peripherals off | `-DHOUSE_C_ENABLE_LCD=0 -DHOUSE_C_ENABLE_LEDS=0 -DHOUSE_C_ENABLE_FAN=0 -DHOUSE_C_ENABLE_BUZZER=0` | 11,022 | 1,149 |
| EV default | Default | 8,276 | 1,034 |
| EV bench | `-DEV_BENCH_TEST=1` | 3,770 | 260 |
| EV USB diagnostic | `-DEV_DIAGNOSTIC=1` | 6,878 | 846 |
| EV battery LED diagnostic | `-DEV_BATTERY_DIAGNOSTIC=1` | 3,276 | 91 |
| EV motor-power diagnostic | Default for `house-c/car/motor_power_test` | 1,210 | 9 |

## Physical and gateway checks

- [ ] Follow the [build and upload instructions](../README.md#hardware-and-build-prerequisites) after approval. Verify the wiring and features with power off, close the gateway before opening COM3, and use 9600 baud and Newline in Serial Monitor.
- [ ] Reset the Arduino. Verify fan off, `SYSTEM READY`, `car_present:false`, `charging:false`, and `simulation_status:"uninitialized"`. Start must be rejected before explicit scenario selection and Reset.
- [ ] In Ready, send the same arrival value twice. Verify `EV DETECTED`, the enabled fan on, yellow LED solid, an optional single arrival tone, and complete JSON for both commands. Confirm five-second snapshots once commands stop.
- [ ] During a maintenance window, follow the [gateway setup](../README.md#gateway-setup) if reconnecting the two devices. Close competing serial and BLE clients, start the staged gateway, and confirm both child devices update. The README gives the exact debug-terminal argument syntax.

## Scenario checks

| Test | Expected result |
|---|---|
| V2H from Reset, Start absent, Arrive | 90% while waiting. After arrival, `EV > HOME`, 8 W discharge, 8 W household demand, 0 W net. Check 30% and 30 Wh discharged at ~225 real seconds. At the limit both transfer powers are zero and the LCD shows `RESERVE REACHED`. |
| H2V from Reset, Start absent, Arrive | 20% while waiting. After arrival, `HOME > EV`, `charging:true`, 10 W charge, and 18 W net. Check 80% and 30 Wh charged at ~180 real seconds. At the limit `charging:false` and the LCD shows `CHARGE COMPLETE`. |
| Auto from explicit Auto Reset | Starts at 50%. Confirm `AUTO IDLE`, no EV transfer, and fan load if enabled while parked. |
| Auto at low or high SOC | Reset H2V to 20% or V2H to 90%, select Auto while disarmed without another Reset, then Start parked. Check H2V to 60% or V2H to 55%, and stable idle at the cutoff. |
| Pause, Resume, Stop, reselect, Reset | Check that paused energy counters and SOC hold, Resume continues, and Stop preserves counters and clears both powers. Reselecting keeps data. Only Reset applies its preset and zeros Wh. |
| Departure during transfer, then arrival again | The next snapshot shows zero powers, `charging:false`, absent, and stopped. The fan switches off. Rearrival updates presence while transfer remains stopped until a new Start. |
| Legacy charging arbitration | With V2H or Auto selected, both `setCharging` values return `scenario_conflict` while the selected scenario and actual flow remain in effect. In initialized H2V, `true` starts or arms and `false` stops. |
| Invalid input and serial recovery | Send a non-boolean presence value, `resetSimulation false`, a frame with trailing text, and a frame over 127 bytes. Each is rejected. Verify that the next valid command applies and produces a complete JSON frame. |

- [ ] Over several intervals, check the LCD stays readable and updates SOC and power only as displayed values change. Confirm the LED patterns and fan response for pause, completion, and stop.
- [ ] If validating optional hardware, power off before disconnecting modules. An unavailable LCD reports `not_detected` or `disabled` as appropriate. With the fan feature disabled, confirm zero household demand and a `no_demand` rejection for manual V2H.

## Dashboard acceptance

- [x] Parse both exports and verify widget layout references, aliases, firmware telemetry keys, default time window, and point-only session energy history.
- [x] Run mocked controller checks for all eight energy and four EV RPC methods, command parameters, delivery and confirmation, initialization, and stale or missing telemetry.
- [x] Render the widget with mocked data in Chrome. Check desktop V2H, the 390 px H2V layout, and stale mode with active-flow animation suppressed.
- [ ] When deploying an update, use the [in-place update steps](../README.md#update-an-existing-phase-6-import). Open the same dashboard outside edit mode and verify the three aliases, fresh house and EV telemetry, and gateway activity. An uninitialized house sample must hide any previous SOC.
- [ ] Start with the EV marked away. Select V2H, verify scenario selection preserves the last SOC, then Reset. Confirm 90%, press Start, and check **WAITING FOR EV** with no flow. Confirm arrival. Verify the arrow points EV → House C, 8 W discharge, 0 W net, and decreasing SOC.
- [ ] Pause and verify zero flow. Resume and verify V2H resumes. Confirm departure and verify that transfer stops and the fan command turns off. Reconfirm arrival and verify the stopped run stays stopped until Start.
- [ ] Select H2V while disarmed. Confirm the Reset prompt appears, cancel once and check counters, then confirm Reset to obtain 20%. Start and confirm arrival if away. Check the House C → EV arrow, 10 W charging, and 18 W net. Verify completion at 80%, 30 Wh charged, and zero active power. Use **Charge on** and **Charge off** in a separate H2V run to verify the legacy boolean action.
- [ ] Select Auto, Reset to 50%, then Start with a confirmed vehicle. Verify **AUTO IDLE**, no flow, and 8 W household demand with the fan enabled. For low and high SOC tests, reset H2V to 20% or V2H to 90%, then select Auto without a second Reset. Check direction and the 60% or 55% cutoff.
- [ ] With authorization and the operator present, stop the local gateway and wait 15 seconds after the last sample. Verify the Stale state, no animated flow, and disabled controls. Restart the gateway and check fresh snapshots restore live controls. If possible, try a device rejection from the existing debug terminal while the dashboard is open and verify the reported reason is visible.
- [ ] Check the 15-minute history against **Latest telemetry**. Verify reset drops in the Wh plot remain separate points and the operational samples show observed state changes with timestamps. Check desktop and mobile layouts in ThingsBoard.

### RPC recovery and repeated-action retest

- [ ] Before sending commands, confirm COM3 is free of a competing serial monitor or gateway instance. If access-denied or read failures continue, record that before assessing widget behavior.
- [ ] Select V2H and Reset an uninitialized session. Record the RPC response and the next firmware state. Verify Ready, 90% SOC, 45 Wh stored, and zero EV transfer counters. Omit authorization headers from shared debugging evidence.
- [ ] Press Start and confirm arrival. Pause, Resume, Stop, mark the vehicle away, and repeat the sequence. Wait for observed telemetry after each action. Switch to H2V while disarmed, Reset, and exercise both H2V charging buttons.
- [ ] Reset after a run and verify the preset and zero transfer counters. Repeat Reset while the same preset and counters are already reported. If no visible change distinguishes that request, the panel must report the ambiguity instead of claiming a new reset.
- [ ] If an unexpected return to initialization occurs, record whether a fresh startup snapshot reports `initializing`, `uninitialized`, `unset`, and `command_status:none`. The panel must hide the old SOC and clear pending confirmation. Avoid issuing an automatic retry.

## Combined physical EV and energy integration

- [ ] Validate marker detection, coast distance, turn direction, final heading, and latched parking on the final track across the expected battery range. Use the [track and parking procedure](../car/README.md#track-and-parking-validation).
- [ ] With both devices running under the same gateway, select and reset V2H and arm the house simulation with the EV marked away. Drive and stop the actual car using the EV controls. Confirm arrival manually and verify the V2H flow and cutoff from the scenario table. Confirm departure and verify that house transfer stops.
- [ ] Repeat the physical sequence for H2V. Verify the charge direction, net demand and cutoff, and make sure EV Reset only changes the physical vehicle. Confirm that house Reset only changes the energy simulation.
