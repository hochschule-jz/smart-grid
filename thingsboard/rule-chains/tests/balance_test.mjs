// Scenario tests for the balancing script (scripts/balance.tbel).
//
//   node thingsboard/rule-chains/tests/balance_test.mjs
//       runs the script in Node with small shims for the TBEL helpers it uses.
//   TB_URL=http://100.89.213.30:8090 TB_USER=... TB_PASSWORD=... node thingsboard/rule-chains/tests/balance_test.mjs
//       also runs every case through ThingsBoard's own TBEL engine (rule chain "Test script" API).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const SCRIPT = readFileSync(join(here, '..', 'scripts', 'balance.tbel'), 'utf8');
const NOW = 1_800_000_000_000;

// Node stand-ins for the TBEL built-ins used by the script.
const runInNode = (msg, metadata) => {
  const fn = new Function('msg', 'metadata', 'msgType', 'parseDouble', SCRIPT);
  return fn(structuredClone(msg), structuredClone(metadata), 'POST_TELEMETRY_REQUEST', parseFloat);
};

let tb = null;
async function runInThingsBoard(msg, metadata) {
  if (!tb) {
    const login = await fetch(`${process.env.TB_URL}/api/auth/login`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: process.env.TB_USER, password: process.env.TB_PASSWORD }),
    });
    tb = { token: (await login.json()).token };
  }
  const res = await fetch(`${process.env.TB_URL}/api/ruleChain/testScript?scriptLang=TBEL`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', 'X-Authorization': `Bearer ${tb.token}` },
    body: JSON.stringify({
      script: SCRIPT, scriptType: 'update', argNames: ['msg', 'metadata', 'msgType'],
      msg: JSON.stringify(msg), metadata, msgType: 'POST_TELEMETRY_REQUEST',
    }),
  });
  const body = await res.json();
  if (body.error) throw new Error(body.error);
  return JSON.parse(body.output);
}

// Metadata as ThingsBoard delivers it after "Load grid state": every value is a string.
const strings = (o) => Object.fromEntries(Object.entries(o).map(([k, v]) => [k, String(v)]));

const house = {
  a: (production) => ({ a_production_w: production, a_ts: NOW - 1000 }),
  b: (soc, mode = 'idle') => ({
    b_soc: soc, b_mode: mode, b_ts: NOW - 1000,
    b_charge_w: mode === 'charge' ? 10 : 0, b_discharge_w: mode === 'discharge' ? 8 : 0,
  }),
  c: (o = {}) => ({
    c_consumption_w: 0, c_car_present: false, c_simulation_status: 'ready', c_scenario: 'h2v',
    c_ev_soc: 50, c_charge_w: 0, c_discharge_w: 0, c_ts: NOW - 1000, ...o,
  }),
  ev: (state) => ({ ev_state: state, ev_ts: NOW - 1000 }),
};

const cases = [
  {
    name: 'sunny, no car: surplus charges the battery',
    meta: { ...house.a(8), ...house.b(50), ...house.c() },
    expect: { battery_plan: 'charge', ev_plan: 'idle', grid_w: -8, plan_grid_w: 2 },
    commands: [['house-b-storage', 'setMode', 'charge']],
  },
  {
    name: 'sunny, battery full: surplus goes to the grid, no command for an idle battery',
    meta: { ...house.a(8), ...house.b(100), ...house.c() },
    expect: { battery_plan: 'idle', grid_export_w: 8, grid_import_w: 0 },
    commands: [],
  },
  {
    name: 'small surplus below the start share does not start the battery',
    meta: { ...house.a(4), ...house.b(50), ...house.c() },
    expect: { battery_plan: 'idle' },
    commands: [],
  },
  {
    name: 'a running battery keeps charging down to the keep share',
    meta: { ...house.a(4), ...house.b(50, 'charge'), ...house.c() },
    expect: { battery_plan: 'charge', grid_w: 6 },
    commands: [],
  },
  {
    name: 'dark, no car, battery charging: battery goes idle',
    meta: { ...house.a(0), ...house.b(50, 'charge'), ...house.c() },
    expect: { battery_plan: 'idle' },
    commands: [['house-b-storage', 'setMode', 'idle']],
  },
  {
    name: 'car parks: house C presence is set from the ev-car state',
    meta: { ...house.a(0), ...house.b(50), ...house.c(), ...house.ev('PARKED') },
    commands: [['house-c-consumer', 'setVehiclePresent', true]],
  },
  {
    name: 'car drives off: presence is cleared',
    meta: { ...house.a(0), ...house.b(50, 'discharge'), ...house.c({ c_car_present: true }), ...house.ev('DRIVING') },
    commands: [['house-c-consumer', 'setVehiclePresent', false]],
  },
  {
    name: 'stale ev-car data leaves presence alone',
    meta: { ...house.a(0), ...house.b(50), ...house.c(), ev_state: 'PARKED', ev_ts: NOW - 60_000 },
    commands: [],
  },
  {
    name: 'deficit with car parked: battery discharges first',
    meta: { ...house.a(0), ...house.b(60), ...house.c({ c_car_present: true, c_consumption_w: 8 }), ...house.ev('PARKED') },
    expect: { battery_plan: 'discharge', ev_plan: 'idle', plan_grid_w: 0 },
    commands: [['house-b-storage', 'setMode', 'discharge']],
  },
  {
    name: 'deficit, battery empty: EV feeds the house (V2H), step 1 = select the scenario',
    meta: { ...house.a(0), ...house.b(0), ...house.c({ c_car_present: true, c_scenario: 'h2v', c_ev_soc: 70 }), ...house.ev('PARKED') },
    expect: { battery_plan: 'idle', ev_plan: 'discharge', plan_ev_w: -8, plan_grid_w: 0 },
    commands: [['house-c-consumer', 'setScenario', 'v2h']],
  },
  {
    name: 'V2H step 2: start the selected scenario',
    meta: { ...house.a(0), ...house.b(0), ...house.c({ c_car_present: true, c_scenario: 'v2h', c_ev_soc: 70 }), ...house.ev('PARKED') },
    expect: { ev_plan: 'discharge' },
    commands: [['house-c-consumer', 'startSimulation', true]],
  },
  {
    name: 'V2H running: nothing to send',
    meta: {
      ...house.a(0), ...house.b(0), ...house.ev('PARKED'),
      ...house.c({ c_car_present: true, c_scenario: 'v2h', c_simulation_status: 'running', c_ev_soc: 70, c_consumption_w: 8, c_discharge_w: 8 }),
    },
    expect: { ev_plan: 'discharge', grid_w: 0 },
    commands: [],
  },
  {
    name: 'EV at reserve: grid covers the deficit and the session stops',
    meta: {
      ...house.a(0), ...house.b(0), ...house.ev('PARKED'),
      ...house.c({ c_car_present: true, c_scenario: 'v2h', c_simulation_status: 'running', c_ev_soc: 30, c_consumption_w: 8 }),
    },
    expect: { ev_plan: 'idle', plan_grid_w: 8 },
    commands: [['house-c-consumer', 'stopSimulation', true]],
  },
  {
    name: 'running in the wrong direction: stop first',
    meta: {
      ...house.a(0), ...house.b(0), ...house.ev('PARKED'),
      ...house.c({ c_car_present: true, c_scenario: 'h2v', c_simulation_status: 'running', c_ev_soc: 70, c_consumption_w: 8, c_charge_w: 10 }),
    },
    expect: { ev_plan: 'discharge' },
    commands: [['house-c-consumer', 'stopSimulation', true]],
  },
  {
    name: 'big surplus with car parked: EV charges before the battery',
    meta: { ...house.a(20), ...house.b(50), ...house.c({ c_car_present: true, c_scenario: 'h2v', c_ev_soc: 40 }), ...house.ev('PARKED') },
    expect: { ev_plan: 'charge', battery_plan: 'idle', plan_grid_w: -2 },
    commands: [['house-c-consumer', 'startSimulation', true]],
  },
  {
    name: 'uninitialized house C: select scenario, then reset before start',
    meta: {
      ...house.a(20), ...house.b(50), ...house.ev('PARKED'),
      ...house.c({ c_car_present: true, c_scenario: 'h2v', c_simulation_status: 'uninitialized', c_ev_soc: '' }),
    },
    expect: { ev_plan: 'charge' },
    commands: [['house-c-consumer', 'resetSimulation', true]],
  },
  {
    name: 'the same command is not repeated within the cooldown',
    meta: { ...house.a(8), ...house.b(50), ...house.c(), cmd_b: 'setMode:charge', cmd_b_ts: NOW - 3000 },
    expect: { battery_plan: 'charge' },
    commands: [],
  },
  {
    name: 'the command is repeated after the cooldown',
    meta: { ...house.a(8), ...house.b(50), ...house.c(), cmd_b: 'setMode:charge', cmd_b_ts: NOW - 15_000 },
    commands: [['house-b-storage', 'setMode', 'charge']],
  },
  {
    name: 'balancing_enabled = false: settlement is computed, no commands',
    meta: { ...house.a(8), ...house.b(50), ...house.c(), ss_balancing_enabled: false },
    expect: { battery_plan: 'charge', balancing_enabled: false },
    commands: [],
  },
  {
    name: 'house A offline counts as zero production',
    meta: { a_production_w: 9, a_ts: NOW - 120_000, ...house.b(50), ...house.c() },
    expect: { production_w: 0, houses_online: '-BC-' },
    commands: [],
  },
  {
    name: 'the incoming message wins over older fetched values',
    msg: { a_production_w: 9, a_ts: NOW },
    meta: { ...house.a(0), ...house.b(50), ...house.c() },
    expect: { production_w: 9, battery_plan: 'charge' },
    commands: [['house-b-storage', 'setMode', 'charge']],
  },
];

const engines = [['node', runInNode]];
if (process.env.TB_URL) engines.push(['thingsboard', runInThingsBoard]);

let failed = 0;
for (const [engine, run] of engines) {
  for (const c of cases) {
    try {
      const result = await run(c.msg ?? {}, strings({ ts: NOW, ...c.meta }));
      const out = result.msg;
      for (const [k, v] of Object.entries(c.expect ?? {})) assert.equal(out[k], v, `${k}`);
      assert.deepEqual(out.commands.map((x) => [x.device, x.method, x.params]), c.commands, 'commands');
      console.log(`ok   [${engine}] ${c.name}`);
    } catch (e) {
      failed++;
      console.log(`FAIL [${engine}] ${c.name}\n     ${e.message.split('\n').join('\n     ')}`);
    }
  }
}
console.log(failed ? `${failed} failed` : 'all passed');
process.exit(failed ? 1 : 0);
