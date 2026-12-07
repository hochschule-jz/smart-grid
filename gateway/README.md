# Gateway

Config template for the ThingsBoard IoT Gateway (serial connector) that each member runs natively on their laptop.

- Server: `100.89.213.30`, MQTT port `1883` (Tailscale)
- One gateway device per laptop: `gateway-a`, `gateway-b`, `gateway-c`
- Serial: 9600 baud, one JSON line per message
- Never commit the access token: use `YOUR_GATEWAY_TOKEN` in committed files.
