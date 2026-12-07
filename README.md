# Smart Grid: three houses, one settlement

University IoT project: three Keyestudio KS0085 Arduino houses form a small smart grid.
House A produces, house B stores, house C consumes and charges an EV (a Keyestudio KS0559 robot car).
Each house talks to a ThingsBoard IoT Gateway on its owner's laptop over USB serial; the gateways
forward over MQTT to a shared ThingsBoard CE 4.3.1.9 server on Julian's Raspberry Pi 5, reached through Tailscale.

```
Arduino (KS0085) --USB serial 9600 baud--> ThingsBoard IoT Gateway (laptop)
    --MQTT 100.89.213.30:1883 (Tailscale)--> ThingsBoard CE (Raspberry Pi 5)
```

The full plan (phases, paper split, open questions) is in [PLAN.md](PLAN.md).

## Repository layout

| Folder | Owner | Contents |
|---|---|---|
| [`house-a/`](house-a/) | Max | House A Producer: Arduino sketch, gateway config |
| [`house-b/`](house-b/) | Julian | House B Storage: Arduino sketch, gateway config |
| [`house-c/`](house-c/) | Ajdin | House C Consumer + EV: Arduino sketch, gateway config, KS0559 car |
| [`gateway/`](gateway/) | Julian | Gateway config template shared by all three laptops |
| [`thingsboard/`](thingsboard/) | Julian | Exported rule chains and dashboards |

## Who does what

Each person owns one house end to end: its Arduino sketch, its gateway on their own laptop,
its single use case and its paper sections.

| House | Single use case | Owner | Hardware | Sends to ThingsBoard | Receives from ThingsBoard |
|---|---|---|---|---|---|
| A Producer | Light sensor + flashlight act as a solar panel; production in watts, LED shows "producing" | Max | Light sensor, LEDs | `light`, `production_w` | `setLed` |
| B Storage | Virtual battery: state of charge, charging and discharging, LEDs or LCD show the level | Julian | LEDs or LCD, button | `soc`, `charge_w`, `discharge_w` | `setMode` (charge, discharge, idle) |
| C Consumer + EV | Household load plus EV charging; detects the parked robot car and starts charging | Ajdin | Car-detection sensor, fan as load, KS0559 robot car | `consumption_w`, `car_present`, `charging` | `setCharging` (on/off) |

Shared roles:

- **Platform and combined use case (Julian):** server, user accounts, Tailscale sharing, the energy-balancing rule chain and the main dashboard.
- **Repo and integration (Julian):** this repo, gateway config template, merging.
- **Paper editor:** to be decided.

## Team agreement

These conventions let three people build separately and still plug together on the first try.

| Topic | Agreement |
|---|---|
| Device names in ThingsBoard | `house-a-producer`, `house-b-storage`, `house-c-consumer`, `ev-car` |
| Gateway devices (one per laptop) | `gateway-a`, `gateway-b`, `gateway-c`, each with its own access token |
| Arduino to laptop | USB serial at 9600 baud, one JSON line per message, e.g. `{"light":612,"production_w":3.4}` |
| Laptop to server | MQTT to `100.89.213.30:1883`, ThingsBoard gateway API |
| Send interval | Every 5 s, plus immediately on an event (car arrives or leaves, button pressed) |
| Commands back to a house | ThingsBoard RPC, forwarded to the Arduino as one JSON line, e.g. `{"method":"setCharging","params":true}` |
| Units | Watts for power, percent for battery level, 0 to 1023 for raw sensor values |
| Code | This repo, one folder per house plus `gateway/` and `thingsboard/` |

**Gateway on each laptop:** the ThingsBoard IoT Gateway runs natively (`pip3 install thingsboard-gateway`),
not in Docker, because Docker on macOS and Windows cannot reach USB serial ports. If its serial setup takes
more than a day, plan B is a small shared Python script (serial in, MQTT out).

## Secrets: never commit tokens

Gateway access tokens and passwords stay on your own laptop. `.gitignore` blocks the real gateway config
(`tb_gateway.yaml` / `tb_gateway.json`), any file with `token` or `secret` in its name, `.env` files and `local/` folders.
Commit a copy named `tb_gateway.example.json` with the token replaced by `YOUR_GATEWAY_TOKEN`
(gateway 3.x uses JSON; YAML is deprecated). Setup steps: [gateway/README.md](gateway/README.md). If a token is ever pushed, tell Julian so the
gateway's credentials can be regenerated in ThingsBoard.

## Your first task

1. Write the Arduino sketch in your house folder: read the sensors and print one JSON line every 5 s at 9600 baud, using the keys above.
2. Check it in the Arduino Serial Monitor.
3. Install the ThingsBoard IoT Gateway on your laptop and enable its serial connector for the Arduino's USB port.
4. Put your gateway's access token (ThingsBoard, **Devices**, `gateway-a/b/c`) in your local gateway config with host `100.89.213.30`, port `1883`.
5. Done when your house device appears in ThingsBoard and **Latest telemetry** updates every 5 s.
6. Commit the sketch and the gateway config (without the token) to your folder.
