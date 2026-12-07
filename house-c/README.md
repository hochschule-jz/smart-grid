# House C: Consumer + EV (Ajdin)

Household load (fan) plus EV charging; detects the parked Keyestudio KS0559 robot car and starts charging.

- ThingsBoard devices: `house-c-consumer` and `ev-car`, via gateway `gateway-c`
- Sends: `consumption_w`, `car_present`, `charging`
- Receives: `setCharging` (on/off)
- Open: which sensor detects the parked car.

Put the Arduino sketch in `sketch/`, the car code in `car/`, and the gateway config (token removed) in `gateway/`.
