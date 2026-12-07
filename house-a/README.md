# House A: Producer (Max)

Light sensor + flashlight act as a solar panel; production in watts, an LED shows "producing".

- ThingsBoard device: `house-a-producer`, via gateway `gateway-a`
- Sends: `light` (0 to 1023), `production_w`
- Receives: `setLed`

Put the Arduino sketch in `sketch/` and the gateway config (token removed) in `gateway/`.
