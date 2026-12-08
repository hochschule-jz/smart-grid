# Smart Grid project: next steps and work split

> Copy of the team plan as of 2026-12-07.

## Where we stand

The shared ThingsBoard server is live, so each of us can now connect our own house from home and build our single use case in parallel.

- **Server:** ThingsBoard CE 4.3 LTS (Apache 2.0) with PostgreSQL in Docker on Julian's Raspberry Pi 5 (umbrelOS, Portainer). Web UI at `http://100.89.213.30:8090`, MQTT on port `1883`.
- **Access:** through Julian's Tailscale network. Julian shares the machine `umbrel-1` with each teammate. Each teammate gets a tenant admin login in the tenant "Smart Grid".
- **Verified:** a test device sent telemetry over MQTT and it showed up in ThingsBoard.
- **Hardware:** all three KS0085 houses are built. House C also has a Keyestudio robot car kit (approved by the lecturers).
- **Repo:** private GitHub repo [hochschule-jz/smart-grid](https://github.com/hochschule-jz/smart-grid) with folders per house, the team agreement in the README and this plan as PLAN.md. Max and Ajdin are collaborators.
- **Paper answer for cloud and on-premise:** ThingsBoard runs on-premise (our Pi) and in any cloud as the same Docker image, so both answers are "yes" and we can show it.

## Next steps

The goal of this round is one result: all three houses send live data to the server. Max, Ajdin and Julian all have ThingsBoard and Tailscale access.

**Julian**

- [x] Create the GitHub repo with folders `house-a`, `house-b`, `house-c`, `gateway`, `thingsboard`; put the team agreement in the README; invite Max and Ajdin.
- [x] Share this plan with Max and Ajdin.
- [ ] Pick the paper editor with the team.
- [x] Gateway template for all three laptops: `gateway/` with JSON configs, serial converters and a setup guide for Windows and macOS.
- [x] House B single use case (phase 3): dashboard `thingsboard/dashboards/house_b_storage.json` with live values and `setMode` buttons, tested end to end.

**Max**

- [x] House A single use case (phase 3) is complete. The [producer dashboard](thingsboard/dashboards/house_a_producer.json) shows live light and production readings. Manual `setLed` controls and automatic LED switching were verified end to end with the physical house and a flashlight.

**Everyone, for their own house** (Max: A, Julian: B, Ajdin: C). Tick a box when all three are done; mark your own house with e.g. **B ✓**.

- [ ] Accept the GitHub invite (check your email or github.com/notifications) and clone the repo: `git clone https://github.com/hochschule-jz/smart-grid` **A ✓** **B ✓**
- [ ] Write the Arduino sketch: read the sensors and print one JSON line every 5 s at 9600 baud, using the keys from the team agreement. **A ✓** **B ✓**
- [ ] Check it in the Arduino Serial Monitor before anything else. **A ✓** **B ✓**
- [ ] Install the ThingsBoard IoT Gateway natively on the laptop (`pip3 install thingsboard-gateway`) and enable its serial connector for the Arduino's USB port. Setup: [gateway/README.md](gateway/README.md). **A ✓** **B ✓**
- [ ] In ThingsBoard, open **Devices**, copy the access token of your own gateway (`gateway-a`, `gateway-b`, `gateway-c`) and put it in the gateway config with host `100.89.213.30`, port `1883`. **A ✓** **B ✓**
- [ ] Done when: your house device appears in ThingsBoard and **Latest telemetry** updates every 5 s. **A ✓** **B ✓**
- [ ] Commit the sketch to your house folder (`sketch/`) and a copy of the gateway config named `tb_gateway.example.json` with the token replaced by `YOUR_GATEWAY_TOKEN` (gateway 3.x uses JSON; YAML is deprecated). The real `tb_gateway.json` stays on your laptop; `.gitignore` blocks it. **A ✓** **B ✓**

**Ajdin, in addition**

- [ ] Decide which sensor detects the parked KS0559 car at House C.

## Who does what

Each person owns one house end to end: its Arduino sketch, its gateway on their own laptop, its single use case and its paper sections. Three shared roles keep the combined use case from falling between the chairs.

| House | Single use case | Owner | Hardware used | Sends to ThingsBoard | Receives from ThingsBoard |
|---|---|---|---|---|---|
| A Producer | Light sensor + flashlight act as a solar panel; production in watts, LED shows "producing" | Max | Light sensor, LEDs | `light`, `production_w` | `setLed` |
| B Storage | Virtual battery: state of charge, charging and discharging, LEDs or LCD show the level | Julian | LEDs or LCD, button | `soc`, `charge_w`, `discharge_w` | `setMode` (charge, discharge, idle) |
| C Consumer + EV | Household load plus EV charging; detects the parked robot car and starts charging | Ajdin | Car-detection sensor, fan as load, robot car | `consumption_w`, `car_present`, `charging` | `setCharging` (on/off) |

**Shared roles** (one each, on top of the own house):

- **Platform and combined use case (Julian):** server, user accounts, Tailscale sharing, the energy-balancing rule chain and the main dashboard. Julian hosts the Pi, so this fits best.
- **Repo and integration (Julian):** GitHub repo, folder per house, gateway config template, the team agreement, merging.
- **Paper editor:** paper template, APA-7 bibliography, diagrams in one consistent style, final page count of 12 to 15.

## Team agreement

See [README.md](README.md#team-agreement).

**Data volume for the process view (estimate):** about 100 bytes per MQTT message including overhead. With 3 houses at 12 messages a minute, that is about 3.6 KB a minute or about 5 MB a day.

**Gateway on each laptop:** the ThingsBoard IoT Gateway runs natively (Python), not in Docker, because Docker on macOS and Windows cannot reach USB serial ports. If its serial setup takes more than a day, plan B is a small shared Python script (serial in, MQTT out) that all three of us use.

## Phases

Five phases, each ending in a check everyone can see in ThingsBoard. The durations assume roughly five weeks to the deadline; we shift them once the real dates are set.

1. **Kick-off (this week, 1 call of 1 hour):** assign houses and shared roles, agree on the team agreement, create the GitHub repo.
   - Done when: every teammate can log in and has their gateway device and token.
2. **Each house online (week 1 to 2, in parallel):** Arduino sketch prints JSON every 5 s, gateway on the own laptop forwards it.
   - Done when: all three devices show live telemetry on the server.
3. **Single use cases (week 2 to 3, in parallel):** own logic and own dashboard per house, including one command back to the house (LED, battery mode, charging on/off).
   - Done when: each person can demo their use case alone, from home.
4. **Combined use case (week 3 to 4, together):** rule chain balances production, storage and consumption: surplus charges the battery, the car charges when production or battery allows, otherwise the grid covers it. One shared dashboard for the whole settlement.
   - Done when: one full run works with all three houses online, plus a backup run with test values.
5. **Paper, pitch and rehearsal (week 4 to 5):** write in parallel from week 3, edit, cost estimate, rehearse the demo twice.
   - Done when: 12 to 15 pages, sources in APA-7, demo rehearsed with the robot car.

**Demo-day fallback:** if the venue network blocks Tailscale, run the same Docker stack on one laptop with all three houses plugged in. That also proves the on-premise answer live.

## Paper split

Everyone writes the part of chapter 2 about their own house; the other chapters are split so each person carries about 4.5 pages. The plan adds up to 14 pages, inside the 12 to 15 limit.

| Chapter | Pages | Writer | Main diagram |
|---|---|---|---|
| 1 Introduction (exactly 1 page) | 1 | Paper editor | none |
| 2 Use case view: houses A, B, C | 0.75 each | Each house owner | Use case diagram per house |
| 2 Use case view: combined use case | 0.75 | Julian | Use case diagram for the settlement |
| 3 Logical view | 2 | Max | Class diagram, state diagram for the battery |
| 4 Development view, incl. why ThingsBoard, cloud and on-premise | 2.5 | Julian | Component and package diagram |
| 5 Process view, incl. 5 s rhythm and data volume | 2.5 | Ajdin | Sequence diagram: car arrives and charges |
| 6 Physical view | 2 | Max | Deployment diagram: Arduino, laptop, Pi, Tailscale |
| 7 Conclusion incl. cost estimate (exactly 1 page) | 1 | Paper editor | none |

**Cost estimate inputs (for chapter 7):** three KS0085 kits, the robot car kit, a Raspberry Pi 5 with SSD, power for the Pi running 24/7, and ThingsBoard CE at no licence cost. Add a commercial variant for comparison, e.g. a small cloud VM per month.

**Sources:** official docs and vendor pages are fine; no Wikipedia, social media or AI. Cite the GitHub repo as a website in APA-7.

## Open questions

- [x] Who owns house A, B and C? A Max, B Julian, C Ajdin; repo: Julian.
- [ ] Who takes the paper editor role?
- [ ] What are the deadlines for the paper, the demo and the pitch?
- [ ] Which sensor detects the parked car at house C (e.g. the PIR or an ultrasonic sensor from the car kit)?
- [x] Robot car model: Keyestudio KS0559.
- [x] Send interval: 5 s, agreed.
- [x] Max has his ThingsBoard login and Tailscale access.
