# House A: Producer (Max)

Light sensor + flashlight act as a solar panel; production in watts, an LED shows "producing".

- ThingsBoard device: `house-a-producer`, via gateway `gateway-a`
- Sends: `light` (0 to 1023), `production_w`, `led_on` (boolean)
- Receives: `setLed`

## First task — USB telemetry

Open `house-a/` as a PlatformIO project in VS Code. Select **Upload**, then
**Serial Monitor**. The project targets an Arduino Uno on COM5 at 9600 baud.

The [producer sketch](sketch/house_a_producer/house_a_producer.ino) samples the
KS0085 photocell on A1 every 5 seconds and emits one JSON line, for example
`{"light":512,"production_w":5.00,"led_on":false}`. The simulated panel scales linearly from
0 W at a raw reading of 0 to 10 W at 1023. Cover the photocell for two readings,
then shine a flashlight on it for two readings. Both values should rise.

## Yellow LED control

Send a one-way ThingsBoard RPC to `house-a-producer` with method `setLed`
and JSON boolean parameter `true` (on) or `false` (off). The gateway sends
the command over USB, for example `{"method":"setLed","params":true}`.
The yellow LED on D5 starts off and holds its commanded state until the next
command or reset. The Arduino reports `led_on` immediately after each command
and with the regular five-second telemetry.
