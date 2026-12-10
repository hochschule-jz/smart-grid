import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { runInNewContext } from 'node:vm';

const read = path => readFile(new URL(path, import.meta.url), 'utf8');
const dashboard = JSON.parse(await read('../thingsboard/dashboards/house_c_consumer.json'));
const widgetType = JSON.parse(await read('../thingsboard/widgets/house_c_controls.json'));
const gateway = JSON.parse(await read('../gateway/serial.example.json'));
const firmware = await read('../sketch/house_c_consumer/house_c_consumer.ino');
const { controllerScript, templateHtml, templateCss } = widgetType.descriptor;
const config = dashboard.configuration;
const widgets = config.widgets;
const panel = Object.values(widgets).find(widget => widget.type === 'rpc');
const positions = config.states.default.layouts.main.widgets;
const aliasName = id => config.entityAliases[id].filter.entityNameFilter;
assert.equal(panel.typeFullFqn, 'tenant.' + widgetType.fqn);
assert.equal(widgetType.descriptor.type, 'rpc');
assert.equal(widgetType.descriptor.resources.length, 0);
assert.equal(aliasName(panel.config.targetDevice.entityAliasId), 'house-c-consumer');
assert.equal(aliasName(panel.config.datasources[0].entityAliasId), 'house-c-consumer');
assert.equal(aliasName(panel.config.datasources[1].entityAliasId), 'gateway-c');
const ev = panel.config.datasources[2].entityAliasId;
assert.equal(aliasName(ev), 'ev-car');
assert.equal(config.entityAliases[ev].filter.resolveMultiple, false);
assert.deepEqual(panel.config.datasources[2].dataKeys.map(key => key.name), ['state', 'line', 'left', 'right', 'reason']);
assert.deepEqual(Object.keys(positions), Object.keys(widgets));
assert.equal(Object.keys(widgets).length, 8);
assert.equal(config.timewindow.realtime.timewindowMs, 900000);
assert.equal(config.timewindow.aggregation.type, 'NONE');
const keys = new Set(panel.config.datasources[0].dataKeys.map(key => key.name));
for (const key of keys) {
  const cStringKey = JSON.stringify(key).replaceAll('"', '\\"');
  assert.ok(firmware.includes(cStringKey), 'Missing firmware key ' + key);
}
for (const widget of Object.values(widgets)) {
  for (const source of widget.config.datasources) assert.ok(config.entityAliases[source.entityAliasId]);
  if (widget !== panel) {
    assert.ok(widget.typeFullFqn.startsWith('system.'));
    assert.ok(positions[widget.id].row >= positions[panel.id].sizeY);
    for (const source of widget.config.datasources) {
      assert.equal(aliasName(source.entityAliasId), 'house-c-consumer');
      for (const key of source.dataKeys) assert.ok(keys.has(key.name));
    }
  }
}
const energyChart = Object.values(widgets).find(widget => widget.config.title.startsWith('Session energy snapshots'));
assert.ok(energyChart.config.datasources[0].dataKeys.every(key =>
  !key.settings.lineSettings.showLine && key.settings.lineSettings.showPoints));

const initial = {
  system_status: 'ready', simulation_status: 'uninitialized', scenario: 'unset', car_present: false,
  energy_mode: 'idle', charge_w: 0, discharge_w: 0, command_status: 'none', command_reason: 'none',
  vehicle_presence_source: 'manual', blocked_reason: 'none', display_status: 'detected',
  fan_on: false, ev_capacity_wh: 50, transferred_wh: 0, h2v_wh: 0, v2h_wh: 0,
  consumption_w: 0, consumption_wh: 0, net_consumption_w: 0
};
const ready = { ...initial, simulation_status: 'ready', scenario: 'v2h', ev_soc: 90, command_status: 'applied' };
const waiting = {
  ...ready, system_status: 'waiting_for_vehicle', simulation_status: 'running', blocked_reason: 'not_parked'
};
const exporting = {
  ...ready, system_status: 'v2h_active', simulation_status: 'running', energy_mode: 'v2h',
  car_present: true, discharge_w: 8, fan_on: true, consumption_w: 8
};
const importing = {
  ...exporting, system_status: 'h2v_active', scenario: 'h2v', energy_mode: 'h2v', ev_soc: 20,
  charge_w: 10, discharge_w: 0, net_consumption_w: 18
};
const autoIdle = {
  ...exporting, scenario: 'auto', system_status: 'auto_idle', blocked_reason: 'auto_idle',
  ev_soc: 50, energy_mode: 'idle', discharge_w: 0, net_consumption_w: 8
};
const away = {
  ...ready, car_present: false, system_status: 'vehicle_departed',
  simulation_status: 'stopped', blocked_reason: 'vehicle_departed'
};

function elements(dataName) {
  return [...templateHtml.matchAll(new RegExp('data-' + dataName + '="([^"]+)"', 'g'))].map(([, value]) =>
    ({ dataset: { [dataName]: value }, textContent: '', disabled: false, hidden: false,
      setAttribute(key, attr) { this[key] = attr; }, closest() { return this; }, focus() { this.focused = true; } }));
}

const list = { field: elements('field'), part: elements('part'), action: elements('action') };
const buttons = Object.fromEntries(list.action.map(element => [element.dataset.action, element]));
const parts = Object.fromEntries(list.part.map(element => [element.dataset.part, element]));
const field = key => list.field.find(element => element.dataset.field === key).textContent;
const click = action => root.click({ target: buttons[action] });
const root = {
  clientWidth: 1024,
  toggleAttribute(name, state) { this[name] = state; },
  querySelectorAll: selector => list[selector.slice(6, -1)],
  contains: element => list.action.includes(element),
  addEventListener(name, callback) { this[name] = callback; },
  removeEventListener(name) { delete this[name]; }
};

const calls = [];
const evCalls = [];
const subscriptions = new Map();
const requests = new Map();
const reportedTime = Date.parse('2026-12-09T21:53:38+01:00');
const oldSocTime = Date.parse('2026-12-09T21:02:45+01:00');
let now = reportedTime - 1000;
let timerTick;
let currentRpc;
const evEntity = { entityId: { entityType: 'DEVICE', id: 'local-ev-device' }, entityName: 'ev-car' };
const self = { ctx: {
  $container: [{ querySelector: () => root }], widget: { config: panel.config },
  defaultSubscription: { rpcEnabled: true },
  subscriptionApi: {
    createSubscription(options, start) {
      assert.equal(start, true);
      return { subscribe({ next }) {
        let id, subscription;
        if (options.type === 'rpc') {
          assert.equal(options.targetDevice.type, 'entity');
          assert.equal(options.targetDevice.entityAliasId, ev);
          id = 'ev-rpc';
          subscription = { id, rpcEnabled: true, getFirstEntityInfo: () => evEntity,
            sendTwoWayCommand(method, parameter, timeout, persistent, pollingInterval, retries) {
              assert.equal(parameter, null);
              assert.equal(timeout, 5000);
              assert.equal(persistent, false);
              assert.equal(pollingInterval, undefined);
              assert.equal(retries, 0);
              return { subscribe(observer) {
                const call = { method, observer, unsubscribe() { this.closed = true; } };
                evCalls.push(call);
                return call;
              } };
            } };
        } else {
          assert.equal(options.type, 'latest');
          assert.equal(options.useDashboardTimewindow, false);
          id = options.datasources[0].entityAliasId;
          subscription = { id, data: [], getFirstEntityInfo: () => id === ev ? evEntity : null };
        }
        subscriptions.set(id, { subscription, receive: options.callbacks.onDataUpdated });
        const request = { unsubscribe() { this.closed = true; } };
        requests.set(id, request);
        next(subscription);
        return request;
      } };
    },
    removeSubscription(id) { subscriptions.delete(id); }
  },
  controlApi: {
    sendOneWayCommand(method, parameter, timeout, persistent) {
      calls.push([method, parameter]);
      assert.equal(timeout, 5000);
      assert.equal(persistent, false);
      return { subscribe(observer) { currentRpc = observer; return { unsubscribe() {} }; } };
    }
  }
} };

function feed(source, values, time = now, offsets = {}) {
  const { subscription, receive } = subscriptions.get(source);
  subscription.data = Object.entries(values).map(([name, value]) => ({
    dataKey: { name }, data: [[time + (offsets[name] || 0), value]]
  }));
  receive(subscription);
}
const house = panel.config.datasources[0].entityAliasId;
const gatewayId = panel.config.datasources[1].entityAliasId;
function sample(values, offsets) {
  now += 10;
  feed(house, values, now, offsets);
}

runInNewContext(controllerScript, {
  self, Date: class extends Date { static now() { return now; } },
  setInterval: callback => { timerTick = callback; return 1; },
  clearInterval: () => { timerTick = null; }
});
self.onInit();
assert.equal(root['data-stacked'], false);
root.clientWidth = 390;
self.onResize();
assert.equal(root['data-compact'], true);
assert.equal(field('freshness'), 'House · unavailable');
assert.equal(buttons.start.disabled, true);
feed(gatewayId, { active: 'true' });
assert.equal(field('gateway'), 'Gateway · active');
sample({ scenario: 'unset', car_present: false });
assert.equal(field('freshness'), 'House · unavailable');
const { scenario: initialScenario, car_present: initialPresence, ...initialRemainder } = initial;
sample(initialRemainder);
assert.equal(field('freshness'), 'House · live');
assert.equal(buttons.start.disabled, true);
assert.equal(field('soc'), '—');
self.ctx.isEdit = true;
self.onEditModeChanged();
assert.equal(buttons.v2h.disabled, true);
click('v2h');
assert.equal(calls.length, 0);
self.ctx.isEdit = false;
self.onEditModeChanged();
click('v2h');
assert.deepEqual(calls.at(-1), ['setScenario', 'v2h']);
currentRpc.next();
assert.match(field('command'), /Waiting/);  // HTTP acceptance alone cannot confirm execution.
// Replay the reported ThingsBoard rows, including the SOC retained from a previous session.
now = reportedTime;
feed(house, {
  scenario: 'v2h', simulation_status: 'uninitialized', system_status: 'ready',
  command_status: 'applied', command_reason: 'none', blocked_reason: 'none', energy_mode: 'idle',
  car_present: false, ev_capacity_wh: 50, charge_w: 0, discharge_w: 0, ev_soc: 73.08
}, now, { ev_soc: oldSocTime - reportedTime });
assert.match(field('command'), /state observed/);
assert.equal(buttons.v2h['aria-pressed'], 'true');
assert.equal(buttons.reset.disabled, false);
assert.equal(buttons.start.disabled, true);
assert.equal(field('soc'), '—');
assert.equal(field('stored'), '—');
assert.equal(field('lcd-line-two'), 'EV INPUT MANUAL');
click('reset');
assert.deepEqual(calls.at(-1), ['resetSimulation', true]);
currentRpc.next();
sample(ready);
assert.equal(field('soc'), '90.0 %');
assert.equal(field('stored'), '45.0 Wh');
click('start');
currentRpc.next();
sample(waiting);
assert.equal(field('lcd-line-one'), 'WAITING FOR EV');
assert.equal(buttons.pause.disabled, false);
click('arrive');
currentRpc.next();
sample(exporting);
assert.equal(parts.diagram.dataset.mode, 'v2h');
assert.equal(field('flow-power'), '8 W');
assert.match(field('explanation'), /fully covering/);
assert.equal(field('lcd-line-one'), 'EV > HOME');
assert.equal(field('lcd-line-two'), 'SOC 90% 8W OUT');
assert.equal(field('fan'), 'On');
assert.equal(buttons.h2v.disabled, true);
assert.equal(parts.legacy.hidden, true);

click('pause');
currentRpc.next();
sample({ ...exporting, system_status: 'paused', simulation_status: 'paused', energy_mode: 'idle', discharge_w: 0 });
assert.equal(buttons.resume.disabled, false);
assert.equal(parts.diagram.dataset.mode, 'idle');
click('resume');
currentRpc.next();
sample(exporting);
click('depart');
currentRpc.next();
sample(away);
assert.equal(field('lcd-line-one'), 'EV DEPARTED');
assert.match(field('explanation'), /stopped after vehicle departure/);
assert.equal(parts.diagram.dataset.mode, 'idle');

click('h2v');
currentRpc.next();
sample({ ...away, scenario: 'h2v', system_status: 'ready', simulation_status: 'ready', blocked_reason: 'none' });
assert.equal(field('soc'), '90.0 %');
const beforeConfirm = calls.length;
click('reset');
assert.equal(parts.confirm.hidden, false);
assert.equal(calls.length, beforeConfirm);
click('cancel-reset');
assert.equal(parts.confirm.hidden, true);
assert.equal(calls.length, beforeConfirm);
click('reset');
click('confirm-reset');
currentRpc.next();
const readyH2v = { ...ready, scenario: 'h2v', ev_soc: 20 };
sample(readyH2v);
assert.equal(parts.legacy.hidden, false);
click('charge-on');
currentRpc.next();
sample({ ...waiting, scenario: 'h2v', ev_soc: 20 });
sample(importing);
assert.equal(parts.diagram.dataset.mode, 'h2v');
assert.equal(field('grid-power'), '18 W');
assert.equal(field('lcd-line-one'), 'HOME > EV');
click('charge-off');
currentRpc.next();
sample({ ...away, scenario: 'h2v', ev_soc: 20, system_status: 'stopped', car_present: true });

click('auto');
currentRpc.next();
sample({ ...ready, scenario: 'auto', car_present: true, ev_soc: 20 });
sample(autoIdle);
click('stop');
currentRpc.next();
sample({ ...away, scenario: 'auto', car_present: true, ev_soc: 20, system_status: 'stopped' });
sample(autoIdle);
assert.equal(field('lcd-line-one'), 'AUTO IDLE');
assert.equal(parts.diagram.dataset.mode, 'idle');
assert.equal(field('house-power'), '8 W');
sample({ ...autoIdle, command_status: 'rejected', command_reason: 'scenario_conflict' });
assert.match(field('rejection'), /scenario conflict/);
sample({ ...ready, system_status: 'completed', simulation_status: 'completed', blocked_reason: 'reserve_reached',
  ev_soc: 30, v2h_wh: 30, transferred_wh: 30 });
assert.equal(field('lcd-line-one'), 'RESERVE REACHED');
assert.equal(field('transferred'), '30.00 Wh');
assert.equal(buttons.start.disabled, true);

sample({ ...importing, charge_w: 0 });
assert.equal(parts.diagram.dataset.mode, 'idle');
assert.match(field('explanation'), /do not confirm/);
sample(exporting, { discharge_w: -1 });
assert.equal(field('freshness'), 'House · live');
assert.equal(parts.diagram.dataset.mode, 'idle');
assert.equal(buttons.depart.disabled, false);
now += 15000;
sample(exporting, { scenario: -15010 });
assert.equal(field('freshness'), 'House · unavailable');
assert.equal(buttons.depart.disabled, true);
sample(exporting);
now += 15000;
timerTick();
assert.equal(field('freshness'), 'House · stale');
assert.equal(parts.diagram.dataset.mode, 'idle');
assert.equal(field('soc'), '—');
assert.equal(buttons.depart.disabled, true);
assert.equal(field('gateway'), 'Gateway · active');
sample({ ...initial, ev_soc: 90 }, { ev_soc: -1 });
assert.equal(field('freshness'), 'House · live');
assert.equal(field('soc'), '—');
click('auto');
currentRpc.next();
now += 20001;
sample(initial);
assert.match(field('command'), /not confirmed/);
click('auto');
currentRpc.error();
assert.match(field('command'), /Waiting for device telemetry/);
sample({ ...initial, scenario: 'auto', command_status: 'applied' });
assert.match(field('command'), /state observed/);

// Scenario and its command result can advance while system_status stays at Ready.
sample(initial);
const readyTime = now;
click('v2h');
currentRpc.next();
const selected = { ...initial, scenario: 'v2h', command_status: 'applied', ev_soc: 73.08 };
sample(selected, { system_status: -10, command_status: -10, ev_soc: -5 });
assert.match(field('command'), /Waiting/);  // An old applied result is insufficient.
sample(selected, { system_status: readyTime - now - 10, ev_soc: -5 });
assert.match(field('command'), /state observed/);
assert.equal(buttons.reset.disabled, false);
assert.equal(field('soc'), '—');  // Even a recently retained reading cannot initialize the battery.

sample({ ...ready, ev_soc: 73.08 }, { ev_soc: -1 });
assert.equal(field('soc'), '—');
assert.equal(buttons.start.disabled, true);
assert.equal(buttons.reset.disabled, false);

function commandAndObserve(action, expectedCall, result, delay = 0) {
  const previous = calls.length;
  assert.equal(buttons[action].disabled, false);
  click(action);
  assert.equal(calls.length, previous + 1);
  assert.deepEqual(calls.at(-1), expectedCall);
  now += delay;
  sample(result);
  assert.match(field('command'), /state observed/);
  currentRpc.next();  // A later transport callback does not replace the telemetry outcome.
  assert.match(field('command'), /state observed/);
}

for (let run = 0; run < 2; run++) {
  sample(ready);
  commandAndObserve('start', ['startSimulation', true], waiting, 6000);
  commandAndObserve('arrive', ['setVehiclePresent', true], exporting);
  commandAndObserve('pause', ['pauseSimulation', true], { ...exporting, system_status: 'paused',
    simulation_status: 'paused', energy_mode: 'idle', discharge_w: 0 });
  commandAndObserve('resume', ['resumeSimulation', true], exporting);
  commandAndObserve('depart', ['setVehiclePresent', false], away);
  commandAndObserve('start', ['startSimulation', true], waiting);
  commandAndObserve('stop', ['stopSimulation', true], { ...away, system_status: 'stopped' });
}

const parked = { ...ready, car_present: true, system_status: 'vehicle_detected', consumption_w: 8, fan_on: true };
sample({ ...parked, ev_soc: 73.08, v2h_wh: 8.46, transferred_wh: 8.46, consumption_wh: 8.46 });
click('reset');
click('confirm-reset');
currentRpc.next();
now += 13000;
sample({ ...parked, consumption_wh: 0.67 });  // First observed sample can follow fan energy accrual.
assert.match(field('command'), /Session reset.*state observed/);
click('reset');
click('confirm-reset');
currentRpc.next();
sample({ ...parked, consumption_wh: 0.70 });
assert.match(field('command'), /Waiting/);  // Retained applied status and reset-shaped state do not prove a repeat reset.
now += 20001;
sample({ ...parked, consumption_wh: 2 });
assert.match(field('command'), /cannot distinguish a new reset/);
assert.doesNotMatch(field('command'), /Session reset/);

const reject = { ...ready, command_status: 'rejected', command_reason: 'invalid_state' };
sample(reject);
click('start');
currentRpc.next();
sample(reject);
assert.match(field('command'), /Waiting/);
now += 20001;
sample(reject);
assert.match(field('command'), /still reports a rejection/);
assert.doesNotMatch(field('command'), /Simulation started/);
commandAndObserve('h2v', ['setScenario', 'h2v'], readyH2v);
commandAndObserve('charge-on', ['setCharging', true], { ...waiting, scenario: 'h2v', ev_soc: 20 });
commandAndObserve('charge-off', ['setCharging', false], { ...away, scenario: 'h2v', ev_soc: 20, system_status: 'stopped' });

sample(ready);
const olderReadyTime = now;
click('start');
assert.equal(buttons.reset.disabled, true);
sample({ ...initial, system_status: 'initializing' });
assert.match(field('command'), /returned to initialization/);
assert.equal(field('soc'), '—');
sample(initial);
feed(house, ready, olderReadyTime);  // Late cached readings cannot revive a previous session.
assert.equal(field('soc'), '—');
assert.equal(buttons.start.disabled, true);
assert.equal(buttons.v2h.disabled, false);
commandAndObserve('v2h', ['setScenario', 'v2h'], { ...initial, scenario: 'v2h', command_status: 'applied' });
assert.equal(buttons.reset.disabled, false);
const uninitializedTime = now;
commandAndObserve('reset', ['resetSimulation', true], ready);
feed(house, initial, uninitializedTime);
assert.equal(field('soc'), '90.0 %');
assert.equal(buttons.start.disabled, false);
const beforeFailedStart = calls.length;
click('start');
click('start');
assert.equal(calls.length, beforeFailedStart + 1);
currentRpc.error();
now += 20001;
sample(ready);
assert.match(field('command'), /delivery failed.*No device state change/);
assert.equal(buttons.start.disabled, false);

const registered = new Map(gateway.devices[0].serverSideRpc.map(rpc => [rpc.method, rpc.withResponse]));
assert.deepEqual(new Set(calls.map(([method]) => method)), new Set(registered.keys()));
for (const [method, parameter] of calls) {
  assert.equal(registered.get(method), false);
  assert.equal(typeof parameter, method === 'setScenario' ? 'string' : 'boolean');
}
assert.deepEqual(new Set(calls.filter(([method]) => method === 'setScenario').map(([, parameter]) => parameter)),
  new Set(['auto', 'h2v', 'v2h']));

const idleEv = { state: 'IDLE', line: 2, left: 0, right: 0, reason: 'none' };
const drivingEv = { ...idleEv, state: 'DRIVING', line: 5, left: 200, right: 170 };
const turningEv = { ...drivingEv, state: 'TURNING', left: 155, right: -155 };
const stoppedEv = { ...idleEv, state: 'STOPPED', reason: 'operator_stop' };
const linkLostEv = { ...idleEv, state: 'LINK_LOST', reason: 'heartbeat_timeout' };
function evSample(values, offsets) {
  now += 10;
  feed(ev, values, now, offsets);
}
function evAck(call, command, telemetry) {
  call.observer.next({ result: { command, ack: 'accepted', telemetry } });
  call.observer.complete();
}
function evClick(action, method) {
  assert.equal(buttons[action].disabled, false);
  const count = evCalls.length;
  click(action);
  assert.equal(evCalls.length, count + 1);
  const call = evCalls.at(-1);
  assert.equal(call.method, method);
  return call;
}

// EV control cannot be sent through the House C RPC subscription or a wrongly resolved alias.
const lastHouseCallCount = calls.length;
assert.equal(buttons['ev-start'].disabled, true);
assert.equal(buttons['ev-stop'].disabled, false);
assert.equal(buttons['ev-status'].disabled, false);
evEntity.entityName = 'ev-car-spare';
evSample(idleEv);
assert.equal(buttons['ev-stop'].disabled, true);
assert.equal(buttons['ev-status'].disabled, true);
assert.equal(field('ev-state'), '—');
evEntity.entityName = 'ev-car';
evSample(idleEv, { right: -1 });
assert.equal(buttons['ev-start'].disabled, true);
assert.match(field('ev-sample-time'), /complete/);
evSample({ ...idleEv, left: 140 });
assert.equal(buttons['ev-start'].disabled, true);
assert.equal(field('ev-state'), '—');
evSample(idleEv);
const originalEvTime = now;
assert.equal(field('ev-state'), 'IDLE');
assert.equal(field('ev-connection'), 'EV link · reporting');
assert.equal(field('ev-pattern'), '010');
assert.equal(field('ev-sensor-left'), 'Clear');
assert.equal(field('ev-sensor-center'), 'Line');
assert.equal(field('ev-sensor-right'), 'Clear');
assert.equal(field('ev-motor-left'), '0');
assert.equal(field('ev-reason'), 'None');
assert.equal(buttons['ev-start'].disabled, false);
feed(ev, drivingEv, originalEvTime - 1000);
assert.equal(field('ev-state'), 'IDLE');

const evSubscription = subscriptions.get('ev-rpc').subscription;
evSubscription.getFirstEntityInfo = () => ({ ...evEntity, entityId: { ...evEntity.entityId, id: 'another-device' } });
timerTick();
assert.equal(buttons['ev-start'].disabled, true);
evSubscription.getFirstEntityInfo = () => evEntity;
timerTick();
self.ctx.isEdit = true;
self.onEditModeChanged();
assert.equal(buttons['ev-start'].disabled, true);
assert.equal(buttons['ev-stop'].disabled, true);
self.ctx.isEdit = false;
self.onEditModeChanged();

// Keep Stop available while waiting for Start. Neither an acknowledgement nor old telemetry confirms driving.
now += 500;
const evStart = evClick('ev-start', 'startVehicle');
click('ev-start');
assert.equal(evCalls.length, 1);
assert.equal(buttons['ev-stop'].disabled, false);
evAck(evStart, 'START');
assert.match(field('ev-command'), /Waiting for fresh EV telemetry/);
feed(ev, drivingEv, now - 100);
assert.match(field('ev-command'), /Waiting for fresh EV telemetry/);
evSample({ ...idleEv, state: 'READY', reason: 'await_tracking_pattern' });
assert.match(field('ev-command'), /Waiting for fresh EV telemetry/);
evSample(drivingEv);
assert.match(field('ev-command'), /START acknowledged.*DRIVING observed/);
assert.equal(buttons['ev-start'].disabled, true);
assert.equal(buttons['ev-reset'].disabled, true);
evSample(turningEv);
assert.equal(field('ev-motor-right'), '-155');
assert.equal(field('ev-state'), 'TURNING');

// Telemetry can arrive ahead of the command response. Require both observations.
const evStop = evClick('ev-stop', 'stopVehicle');
evSample(stoppedEv);
assert.match(field('ev-command'), /Waiting for Arduino acknowledgement/);
evAck(evStop, 'STOP');
assert.match(field('ev-command'), /STOP acknowledged.*STOPPED observed/);
assert.equal(field('ev-reason'), 'operator stop');
const evReset = evClick('ev-reset', 'resetVehicle');
evAck(evReset, 'RESET');
assert.match(field('ev-command'), /Waiting for fresh EV telemetry/);
evSample(idleEv);
assert.match(field('ev-command'), /RESET acknowledged.*IDLE observed/);
assert.equal(buttons['ev-start'].disabled, false);

// Stale data is hidden and never arms Start. The RPC snapshot alone does not populate the display.
now += 15000;
timerTick();
assert.equal(field('ev-state'), '—');
assert.equal(field('ev-sensor-center'), '—');
assert.equal(field('ev-motor-right'), '—');
assert.equal(field('ev-connection'), 'EV link · unconfirmed');
assert.match(field('ev-sample-time'), /^Stale/);
assert.equal(buttons['ev-start'].disabled, true);
assert.equal(buttons['ev-stop'].disabled, false);
const status = evClick('ev-status', 'getVehicleStatus');
evAck(status, 'STATUS', idleEv);
assert.equal(field('ev-state'), '—');
assert.match(field('ev-command'), /Waiting for fresh EV telemetry/);
evSample({ ...idleEv, line: 7 });
assert.match(field('ev-command'), /STATUS acknowledged.*fresh telemetry received/);
assert.equal(buttons['ev-start'].disabled, true);
assert.equal(field('ev-sensor-right'), 'Line');
evSample(idleEv);

// A timeout or invalid acknowledgement never shows success and does not rearm Start.
const ambiguousStart = evClick('ev-start', 'startVehicle');
ambiguousStart.observer.error({ status: 504 });
evSample(idleEv);
assert.match(field('ev-command'), /No Arduino acknowledgement/);
assert.equal(buttons['ev-start'].disabled, true);
const rejectReset = evClick('ev-reset', 'resetVehicle');
rejectReset.observer.next({ error: 'ble_unavailable' });
assert.match(field('ev-command'), /EV RPC error.*ble_unavailable/);
assert.equal(buttons['ev-start'].disabled, true);
const invalidReset = evClick('ev-reset', 'resetVehicle');
evAck(invalidReset, 'STOP');
assert.match(field('ev-command'), /No Arduino acknowledgement/);
assert.equal(buttons['ev-start'].disabled, true);
const repeatedReset = evClick('ev-reset', 'resetVehicle');
evAck(repeatedReset, 'RESET');
assert.match(field('ev-command'), /Waiting for fresh EV telemetry/);
evSample(idleEv);
assert.equal(buttons['ev-start'].disabled, false);

// Stop supersedes in-flight Start, and late responses cannot confirm the superseded command.
const superseded = evClick('ev-start', 'startVehicle');
const emergencyStop = evClick('ev-stop', 'stopVehicle');
assert.equal(superseded.closed, true);
evAck(superseded, 'START');
evSample(linkLostEv);
evAck(emergencyStop, 'STOP');
assert.match(field('ev-command'), /STOP acknowledged.*LINK_LOST observed/);
const restore = evClick('ev-reset', 'resetVehicle');
evAck(restore, 'RESET');
evSample(idleEv);
const lost = evClick('ev-start', 'startVehicle');
evAck(lost, 'START');
evSample(linkLostEv);
assert.match(field('ev-command'), /LINK_LOST before driving was confirmed/);
assert.equal(buttons['ev-start'].disabled, true);

const pendingStatus = evClick('ev-status', 'getVehicleStatus');
evAck(pendingStatus, 'STATUS', linkLostEv);
now += 20000;
timerTick();
assert.match(field('ev-command'), /expected EV state was not confirmed/);
assert.equal(calls.length, lastHouseCallCount);
assert.deepEqual(new Set(evCalls.map(({ method }) => method)),
  new Set(['startVehicle', 'stopVehicle', 'resetVehicle', 'getVehicleStatus']));
self.onDestroy();
assert.equal(pendingStatus.closed, true);
assert.equal(subscriptions.size, 0);
assert.equal(timerTick, null);
assert.ok([...requests.values()].every(request => request.closed));
console.log('Exports and mocked widget tests passed for all eight energy RPCs and four EV RPCs, including routing, stale data and delayed confirmations.');
