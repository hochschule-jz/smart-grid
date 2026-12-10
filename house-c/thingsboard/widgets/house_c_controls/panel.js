(() => {
  const STALE_MS = 15000;
  const CONFIRM_MS = 20000;
  const RPC_TIMEOUT_MS = 5000;
  const PRESETS = { v2h: 90, h2v: 20, auto: 50 };
  const SCENARIOS = { unset: 'Unselected', v2h: 'Vehicle to home', h2v: 'Home to vehicle', auto: 'Automatic' };
  const SIMULATION = {
    uninitialized: 'Initialization required', ready: 'Ready', running: 'Running',
    paused: 'Paused', completed: 'Completed', stopped: 'Stopped', blocked: 'Blocked', error: 'Error'
  };
  const REASONS = {
    setup_required: 'Select a scenario and reset to initialize the battery.',
    invalid_state: 'This action is unavailable in the current state.',
    scenario_conflict: 'External charging request rejected due to scenario conflict.',
    not_parked: 'Waiting for vehicle arrival.',
    vehicle_departed: 'Energy transfer stopped after vehicle departure.',
    reserve_reached: 'Minimum battery reserve reached.',
    target_reached: 'Charging target reached.',
    auto_charge_target: 'Automatic charging reached its 60% target.',
    auto_discharge_limit: 'Automatic discharge reached its 55% limit.',
    no_demand: 'V2H requires household demand.',
    auto_idle: 'Automatic mode is idle.',
    invalid_command: 'House C rejected the command format.',
    invalid_params: 'House C rejected the command parameter.',
    model_error: 'House C reported a simulation error.'
  };
  const LCD = {
    initializing: 'SYSTEM STARTING', ready: 'SYSTEM READY', waiting_for_vehicle: 'WAITING FOR EV',
    vehicle_detected: 'EV DETECTED', vehicle_departed: 'EV DEPARTED', v2h_active: 'EV > HOME',
    h2v_active: 'HOME > EV', auto_idle: 'AUTO IDLE', paused: 'TRANSFER PAUSED',
    stopped: 'TRANSFER STOPPED', blocked: 'TRANSFER BLOCKED', error: 'SYSTEM ERROR'
  };
  const LED = {
    initializing: 'White slow blink', ready: 'White solid', waiting_for_vehicle: 'White slow blink',
    vehicle_detected: 'Yellow solid', vehicle_departed: 'White solid', v2h_active: 'White solid · yellow slow blink',
    h2v_active: 'White solid · yellow slow blink', auto_idle: 'White solid',
    paused: 'White slow blink · yellow solid', completed: 'Both solid', stopped: 'White solid',
    blocked: 'Yellow fast blink', error: 'Both fast blink'
  };
  const DASH = '—';
  const EV_COUNTERS = ['h2v_wh', 'v2h_wh', 'transferred_wh'];
  const VEHICLE_KEYS = ['state', 'line', 'left', 'right', 'reason'];
  const VEHICLE_TERMINAL = new Set(['STOPPED', 'LINK_LOST', 'PARKED', 'ERROR']);
  const VEHICLE_STATES = new Set(['IDLE', 'READY', 'DRIVING', 'RECOVERING', 'TURNING', ...VEHICLE_TERMINAL]);
  const TRACKING_PATTERNS = new Set([1, 2, 3, 4, 6]);
  const vehicleControls = {
    'ev-start': ['startVehicle', 'START', sample => sample.state === 'DRIVING' && (sample.left !== 0 || sample.right !== 0)],
    'ev-stop': ['stopVehicle', 'STOP', sample => ['STOPPED', 'LINK_LOST'].includes(sample.state) && motorsStopped(sample)],
    'ev-reset': ['resetVehicle', 'RESET', sample => sample.state === 'IDLE' && motorsStopped(sample)],
    'ev-status': ['getVehicleStatus', 'STATUS', () => true]
  };
  const controls = {
    v2h: ['setScenario', 'v2h', 'V2H selected', state => state.scenario === 'v2h'],
    h2v: ['setScenario', 'h2v', 'H2V selected', state => state.scenario === 'h2v'],
    auto: ['setScenario', 'auto', 'Automatic selected', state => state.scenario === 'auto'],
    arrive: ['setVehiclePresent', true, 'Vehicle arrived', state => bool(state.car_present) === true],
    depart: ['setVehiclePresent', false, 'Vehicle departed', state => bool(state.car_present) === false],
    start: ['startSimulation', true, 'Simulation started', state => state.simulation_status === 'running'],
    pause: ['pauseSimulation', true, 'Simulation paused', state => state.simulation_status === 'paused'],
    resume: ['resumeSimulation', true, 'Simulation resumed', state => state.simulation_status === 'running'],
    stop: ['stopSimulation', true, 'Simulation stopped', state => state.simulation_status === 'stopped'],
    reset: ['resetSimulation', true, 'Session reset', (state, scenario) =>
      state.scenario === scenario && state.simulation_status === 'ready' &&
      num(state.ev_soc) === PRESETS[scenario] &&
      EV_COUNTERS.every(key => num(state[key]) === 0)],
    'charge-on': ['setCharging', true, 'H2V started', state => state.scenario === 'h2v' && state.simulation_status === 'running'],
    'charge-off': ['setCharging', false, 'H2V stopped', state => state.scenario === 'h2v' && state.simulation_status === 'stopped']
  };

  let root, fields, buttons, parts, subscriptionRequests, subscriptionIds, timer, delivery;
  let frame, gateway, pending, notice, confirmScenario;
  let evFrame, evRpc, evDelivery, evPending, evNotice, evNeedsReset;
  let targetConfigured = false;
  let alive = false;

  function num(value) {
    if (typeof value !== 'number' && (typeof value !== 'string' || value.trim() === '')) return null;
    const number = Number(value);
    return Number.isFinite(number) ? number : null;
  }

  function bool(value) {
    if (value === true || value === 'true') return true;
    if (value === false || value === 'false') return false;
    return null;
  }

  function reading(value, unit, decimals = 0) {
    const number = num(value);
    return number === null ? DASH : number.toFixed(decimals) + ' ' + unit;
  }

  function latestSamples(data) {
    const samples = {};
    for (const series of data || []) {
      if (!series.dataKey) continue;
      const key = series.dataKey.name;
      for (const [timestamp, value] of series.data || []) {
        const time = num(timestamp);
        if (time > 0 && (!samples[key] || time >= samples[key].time)) samples[key] = { time, value };
      }
    }
    return samples;
  }

  function readFrame(data) {
    if (!data || !data.length) return null;
    const samples = { ...frame?.samples };
    for (const [key, incoming] of Object.entries(latestSamples(data))) {
      if (!samples[key] || incoming.time >= samples[key].time) samples[key] = incoming;
    }
    return { time: samples.system_status?.time, samples };
  }

  function isFresh(time, now) {
    const age = now - time;
    return age >= -5000 && age < STALE_MS;
  }

  function liveState(now) {
    if (!frame || !isFresh(frame.time, now)) return null;
    const state = {};
    for (const [key, sample] of Object.entries(frame.samples)) {
      if (isFresh(sample.time, now) && sample.value !== null && sample.value !== undefined) state[key] = sample.value;
    }
    const knownSystem = Object.hasOwn(LCD, state.system_status) || state.system_status === 'completed';
    if (!knownSystem || !Object.hasOwn(SCENARIOS, state.scenario) ||
        !Object.hasOwn(SIMULATION, state.simulation_status) || bool(state.car_present) === null) return null;

    // ThingsBoard can retain the last initialized SOC when firmware restarts and omits the key.
    const soc = num(state.ev_soc);
    if (state.system_status === 'initializing' || state.simulation_status === 'uninitialized' ||
        state.scenario === 'unset' || soc === null || soc < 0 || soc > 100 ||
        frame.samples.ev_soc.time < frame.samples.simulation_status.time) delete state.ev_soc;
    return state;
  }

  function effectiveFlow(state) {
    if (!state || state.simulation_status !== 'running' || bool(state.car_present) !== true) return 'idle';
    const charge = num(state.charge_w);
    const discharge = num(state.discharge_w);
    // Never use independent latest values to assemble an active flow from different snapshots.
    const time = frame.samples.system_status.time;
    const flowKeys = ['simulation_status', 'car_present', 'scenario', 'energy_mode', 'charge_w', 'discharge_w'];
    if (!flowKeys.every(key => frame.samples[key]?.time === time)) return 'idle';
    if (state.scenario !== 'auto' && state.scenario !== state.energy_mode) return 'idle';
    if (state.system_status === 'h2v_active' && state.energy_mode === 'h2v' && charge > 0 && discharge === 0) return 'h2v';
    if (state.system_status === 'v2h_active' && state.energy_mode === 'v2h' && discharge > 0 && charge === 0) return 'v2h';
    return 'idle';
  }

  function allowed(action, state) {
    if (!state || pending || self.ctx.isPreview || self.ctx.isEdit || !targetConfigured ||
        !self.ctx.defaultSubscription || self.ctx.defaultSubscription.rpcEnabled !== true ||
        state.system_status === 'initializing') return false;
    const status = state.simulation_status;
    const disarmed = status !== 'running' && status !== 'paused';
    const healthy = status !== 'error';
    const selected = state.scenario !== 'unset';
    const present = bool(state.car_present);
    const soc = num(state.ev_soc);
    const canStart = healthy && disarmed && selected && status !== 'uninitialized' && soc !== null &&
      !(state.scenario === 'v2h' && (soc <= 30 || state.blocked_reason === 'no_demand')) &&
      !(state.scenario === 'h2v' && soc >= 80);

    switch (action) {
      case 'v2h': case 'h2v': case 'auto': return healthy && disarmed && state.scenario !== action;
      case 'arrive': return healthy && present === false;
      case 'depart': return present === true;
      case 'start': return canStart;
      case 'pause': return status === 'running';
      case 'resume': return status === 'paused';
      case 'stop': return healthy && (status === 'running' || status === 'paused' || bool(state.fan_on) === true);
      case 'reset': return selected && disarmed;
      case 'charge-on': return state.scenario === 'h2v' && canStart;
      case 'charge-off': return state.scenario === 'h2v' && (status === 'running' || status === 'paused');
      default: return false;
    }
  }

  function explanation(state, flow) {
    if (flow === 'v2h') {
      return num(state.net_consumption_w) === 0 && num(state.consumption_w) > 0
        ? 'The EV is supplying House C and fully covering household demand.'
        : 'The EV is supplying energy to House C.';
    }
    if (flow === 'h2v') return 'House C is charging the EV.';
    if ((state.energy_mode && state.energy_mode !== 'idle') || num(state.charge_w) > 0 || num(state.discharge_w) > 0) {
      return 'Reported state and transfer power do not confirm a current energy flow.';
    }
    if (REASONS[state.blocked_reason]) return REASONS[state.blocked_reason];
    if (state.simulation_status === 'uninitialized') {
      return state.scenario === 'unset' ? 'Select a scenario, then reset to initialize the battery.'
        : 'Reset to initialize the battery for the selected scenario.';
    }
    if (state.simulation_status === 'paused') return 'Energy transfer paused.';
    if (state.simulation_status === 'stopped') return 'Energy transfer stopped. Start to arm another run.';
    if (state.simulation_status === 'completed') return 'The simulation reached its battery limit.';
    if (state.simulation_status === 'error') return 'House C reported an error. Reset when ready.';
    if (state.system_status === 'initializing') return 'House C is starting.';
    if (bool(state.car_present)) return 'Vehicle detected. Energy transfer ready.';
    return 'Bay clear. Start to arm the selected scenario before confirming arrival.';
  }

  function lcdLines(state) {
    if (!state) return ['STATE UNKNOWN', DASH];
    const title = state.system_status === 'completed'
      ? state.blocked_reason === 'reserve_reached' ? 'RESERVE REACHED' : 'CHARGE COMPLETE'
      : LCD[state.system_status] || 'STATUS UNKNOWN';
    const soc = num(state.ev_soc);
    if (soc === null) {
      return [title, bool(state.fan_on) ? 'FAN ON ' + reading(state.consumption_w, 'W').replace(' ', '') + ' SIM' : 'EV INPUT MANUAL'];
    }
    const prefix = 'SOC ' + Math.floor(soc) + '% ';
    if (num(state.charge_w) > 0) return [title, prefix + state.charge_w + 'W IN'];
    if (num(state.discharge_w) > 0) return [title, prefix + state.discharge_w + 'W OUT'];
    return [title, prefix + 'FAN ' + (num(state.consumption_w) ?? DASH) + 'W'];
  }

  function show(key, value) {
    if (fields[key].textContent !== value) fields[key].textContent = value;
  }

  function resetChanged(state, command) {
    const before = command.before;
    const beforeUse = num(before.consumption_wh);
    const afterUse = num(state.consumption_wh);
    return before.simulation_status !== 'ready' ||
      (num(before.ev_soc) !== null && num(before.ev_soc) !== PRESETS[command.scenario]) ||
      EV_COUNTERS.some(key => num(before[key]) > 0) ||
      (beforeUse !== null && afterUse !== null && afterUse < beforeUse);
  }

  function evDeviceId(subscription) {
    const info = subscription?.getFirstEntityInfo?.();
    return info?.entityName === 'ev-car' && info.entityId?.entityType === 'DEVICE' ? info.entityId.id : null;
  }

  function readEvFrame(data, subscription) {
    const device = evDeviceId(subscription);
    if (!device || !data?.length) return null;
    const samples = evFrame?.device === device ? { ...evFrame.samples } : {};
    for (const [key, incoming] of Object.entries(latestSamples(data))) {
      if (VEHICLE_KEYS.includes(key) && incoming.time <= Date.now() + 5000 &&
          (!samples[key] || incoming.time >= samples[key].time)) samples[key] = incoming;
    }
    return { device, time: samples.state?.time, samples };
  }

  function vehicleValues(values) {
    const { state, reason } = values || {};
    const [line, left, right] = [values?.line, values?.left, values?.right].map(num);
    if (!VEHICLE_STATES.has(state) || !Number.isInteger(line) || line < 0 || line > 7 ||
        ![left, right].every(effort => Number.isInteger(effort) && Math.abs(effort) <= 255) ||
        typeof reason !== 'string' || !/^[a-z_]{1,32}$/.test(reason)) return null;
    if ((state === 'IDLE' || VEHICLE_TERMINAL.has(state)) && (left !== 0 || right !== 0)) return null;
    return { state, line, left, right, reason };
  }

  function liveEv(now) {
    const time = evFrame?.time;
    if (!isFresh(time, now) || !VEHICLE_KEYS.every(key => evFrame.samples[key]?.time === time)) return null;
    const values = vehicleValues(Object.fromEntries(VEHICLE_KEYS.map(key => [key, evFrame.samples[key].value])));
    return values && { ...values, time, device: evFrame.device };
  }

  function motorsStopped(sample) {
    return sample.left === 0 && sample.right === 0;
  }

  function evAllowed(action, sample) {
    const device = evDeviceId(evRpc);
    if (self.ctx.isEdit || self.ctx.isPreview || !device || evRpc.rpcEnabled !== true) return false;
    if (action === 'ev-stop') return evPending?.action !== 'ev-stop';
    if (evPending) return false;
    if (action === 'ev-status') return true;
    if (sample?.device !== device || !motorsStopped(sample)) return false;
    if (action === 'ev-reset') return sample.state === 'IDLE' || VEHICLE_TERMINAL.has(sample.state);
    return action === 'ev-start' && !evNeedsReset && sample.state === 'IDLE' &&
      sample.reason === 'none' && TRACKING_PATTERNS.has(sample.line);
  }

  function finishEv(text, tone) {
    evNotice = { text, tone };
    evPending = null;
  }

  function resolveEv(sample, now) {
    const request = evPending;
    if (!request) return;
    if (evDeviceId(evRpc) !== request.device) {
      finishEv('EV target changed. The pending command could not be confirmed.', 'warn');
      return;
    }
    if (now >= request.expires) {
      finishEv(request.accepted ? 'Arduino acknowledged the command. The expected EV state was not confirmed.'
        : 'No Arduino acknowledgement. Check EV state before sending another command.', 'warn');
      return;
    }
    if ((!request.observed || !isFresh(request.observed.time, now)) &&
        sample?.device === request.device && sample.time > request.after) {
      const matches = vehicleControls[request.action][2];
      if (matches(sample) || request.action === 'ev-start' && VEHICLE_TERMINAL.has(sample.state)) {
        request.observed = sample;
      }
    }
    const observed = request.observed;
    if (!request.accepted || !observed || !isFresh(observed.time, now)) return;
    if (request.action === 'ev-start' && VEHICLE_TERMINAL.has(observed.state)) {
      finishEv('Arduino accepted START. EV reported ' + observed.state + ' before driving was confirmed.', 'warn');
      return;
    }
    if (request.action === 'ev-reset') evNeedsReset = false;
    const label = vehicleControls[request.action][1];
    finishEv(label + ' acknowledged · ' + (request.action === 'ev-status' ? 'fresh telemetry received.'
      : observed.state + ' observed in telemetry.'), 'good');
  }

  function evCommandMessage(sample) {
    if (evPending) return evPending.accepted ? 'Arduino acknowledged. Waiting for fresh EV telemetry…'
      : 'Waiting for Arduino acknowledgement…';
    if (evNotice) return evNotice.text;
    if (self.ctx.isEdit || self.ctx.isPreview) return 'Exit edit or preview mode to send commands.';
    if (!evDeviceId(evRpc) || evRpc.rpcEnabled !== true) return 'EV controls are waiting for the device alias.';
    if (!sample) return 'Get Status to check the EV link.';
    if (evNeedsReset) return 'Reset the stationary EV before starting another run.';
    if (sample.state === 'IDLE' && !TRACKING_PATTERNS.has(sample.line)) {
      return 'Place the EV on a valid tracking pattern to enable Start.';
    }
    return 'EV controls use the latest confirmed state.';
  }

  function renderEv(now) {
    const sample = liveEv(now);
    resolveEv(sample, now);
    for (const action of Object.keys(vehicleControls)) buttons[action].disabled = !evAllowed(action, sample);

    const old = evFrame?.time && !isFresh(evFrame.time, now);
    show('ev-connection', sample ? 'EV link · reporting' : old ? 'EV link · unconfirmed' : 'EV link · unknown');
    fields['ev-connection'].dataset.tone = sample ? 'good' : old ? 'warn' : 'muted';
    const last = evFrame?.time && new Date(evFrame.time).toLocaleTimeString('en-GB');
    show('ev-sample-time', sample ? 'Live · last sample ' + last : old ? 'Stale · last sample ' + last
      : last ? 'Waiting for a complete EV sample' : 'Waiting for EV telemetry');
    show('ev-state', sample?.state ?? DASH);
    show('ev-pattern', sample ? sample.line.toString(2).padStart(3, '0') : DASH);
    for (const [sensor, bit] of [['left', 4], ['center', 2], ['right', 1]]) {
      const key = 'ev-sensor-' + sensor;
      show(key, sample ? sample.line & bit ? 'Line' : 'Clear' : DASH);
      fields[key].dataset.tone = sample && (sample.line & bit) ? 'good' : 'muted';
    }
    show('ev-motor-left', sample ? String(sample.left) : DASH);
    show('ev-motor-right', sample ? String(sample.right) : DASH);
    show('ev-reason', sample ? sample.reason === 'none' ? 'None' : sample.reason.replaceAll('_', ' ') : DASH);
    show('ev-command', evCommandMessage(sample));
    fields['ev-command'].dataset.tone = !evPending && evNotice ? evNotice.tone : 'muted';
  }

  function resolvePending(state, now) {
    if (!pending) return;
    if (state && ((state.system_status === 'initializing' && frame.time > pending.previousSystemTime) ||
        (pending.before.simulation_status !== 'uninitialized' && state.simulation_status === 'uninitialized' &&
         frame.samples.simulation_status.time > pending.previousSimulationTime))) {
      notice = { text: 'House C returned to initialization. The pending command could not be confirmed.', tone: 'warn' };
      pending = null;
      return;
    }
    if (state && frame.samples.command_status?.time > pending.previousStatusTime && state.command_status) {
      if (state.command_status === 'applied') pending.repeatedRejection = null;
      const resultTime = frame.samples[pending.resultKey]?.time;
      if (state.command_status === 'applied' && resultTime > pending.previousResultTime &&
          pending.matches(state, pending.scenario)) {
        const isReset = pending.action === 'reset';
        const countersCurrent = isReset && EV_COUNTERS.every(key => frame.samples[key]?.time >= resultTime);
        // A delayed sample may already contain household use from the new session.
        if (!isReset || (countersCurrent && resetChanged(state, pending))) {
          notice = { text: pending.label + ' · state observed in telemetry.', tone: 'good' };
          pending = null;
          return;
        }
        if (countersCurrent) pending.resetIndistinguishable = true;
      } else if (state.command_status === 'rejected' && state.command_reason &&
                 frame.samples.command_reason.time === frame.samples.command_status.time) {
        const reason = REASONS[state.command_reason] || 'Check the reported command reason.';
        if (pending.before.command_status !== 'rejected' || pending.before.command_reason !== state.command_reason) {
          notice = { text: 'Device reports a rejection. ' + reason, tone: 'warn' };
          pending = null;
          return;
        }
        pending.repeatedRejection = reason;
      }
    }
    if (now >= pending.expires) {
      const text = pending.resetIndistinguishable ? 'Reset state observed. Telemetry cannot distinguish a new reset from the previous state.'
        : pending.repeatedRejection ? 'Requested state was not confirmed. Device still reports a rejection. ' + pending.repeatedRejection
          : pending.deliveryFailed ? 'RPC delivery failed. No device state change was confirmed.'
            : 'Requested state was not confirmed. Check the latest House C state.';
      notice = { text, tone: 'warn' };
      pending = null;
    }
  }

  function render() {
    if (!alive || !root) return;
    const now = Date.now();
    const state = liveState(now);
    const quality = state ? 'live' : frame?.time && !isFresh(frame.time, now) ? 'stale' : 'unavailable';
    resolvePending(state, now);
    if (confirmScenario && (!allowed('reset', state) || state.scenario !== confirmScenario)) confirmScenario = null;
    parts.confirm.hidden = !confirmScenario;
    parts.legacy.hidden = !state || state.scenario !== 'h2v';

    for (const action of Object.keys(controls)) {
      const button = buttons[action];
      button.disabled = !!confirmScenario || !allowed(action, state);
      if (Object.hasOwn(PRESETS, action)) button.setAttribute('aria-pressed', String(state && state.scenario === action || false));
    }
    buttons['confirm-reset'].disabled = !confirmScenario;
    show('freshness', 'House · ' + quality);
    fields.freshness.dataset.tone = quality === 'live' ? 'good' : quality === 'stale' ? 'warn' : 'muted';
    show('gateway', gateway === null ? 'Gateway · unknown' : gateway ? 'Gateway · active' : 'Gateway · inactive');
    fields.gateway.dataset.tone = gateway === null ? 'muted' : gateway ? 'good' : 'warn';
    show('sample-time', frame?.time ? 'Last sample ' + new Date(frame.time).toLocaleTimeString('en-GB') : 'Waiting for telemetry');

    const flow = effectiveFlow(state);
    const demand = state && state.consumption_w;
    const charge = state && state.charge_w;
    const discharge = state && state.discharge_w;
    const soc = state && state.simulation_status !== 'uninitialized' ? num(state.ev_soc) : null;
    const capacity = state ? num(state.ev_capacity_wh) : null;
    const present = state ? bool(state.car_present) : null;
    parts.diagram.dataset.mode = flow;
    show('mode', flow === 'idle' ? state ? 'Idle' : 'Unconfirmed' : flow.toUpperCase());
    fields.mode.dataset.tone = flow === 'idle' ? 'muted' : flow;
    show('flow-power', state ? reading(flow === 'h2v' ? charge : flow === 'v2h' ? discharge : 0, 'W') : DASH);
    show('direction', flow === 'h2v' ? 'House to vehicle' : flow === 'v2h' ? 'Vehicle to house' : state ? 'No confirmed transfer' : 'State unconfirmed');
    show('house-flow', reading(demand, 'W') + (state ? ' demand' : ''));
    show('ev-flow', present === null ? DASH : present ? 'Present · manual' : 'Away · manual');
    show('simulation', state ? SIMULATION[state.simulation_status] : 'State unconfirmed');
    const message = state ? explanation(state, flow) : quality === 'stale'
      ? 'Device connection interrupted. Current state cannot be confirmed.'
      : 'Waiting for current House C control state.';
    show('explanation', message);
    parts.explanation.dataset.tone = !state || ['blocked', 'error'].includes(state.simulation_status) ? 'warn'
      : flow !== 'idle' ? 'good' : 'muted';
    const rejection = state && state.command_status === 'rejected' ? REASONS[state.command_reason] || 'Device reports a rejected command.' : '';
    fields.rejection.hidden = !rejection || rejection === message;
    show('rejection', rejection);

    show('soc', reading(soc, '%', 1));
    parts['soc-gauge'].hidden = soc === null;
    if (soc !== null) parts['soc-gauge'].value = soc;
    show('stored', reading(soc === null || capacity === null ? null : soc * capacity / 100, 'Wh', 1));
    show('capacity', 'Capacity ' + reading(capacity, 'Wh'));
    show('powers', state ? reading(charge, 'W') + ' / ' + reading(discharge, 'W') : DASH);
    show('transferred', reading(state && state.transferred_wh, 'Wh', 2));
    show('directional-energy', 'H2V ' + reading(state && state.h2v_wh, 'Wh', 2) + ' · V2H ' + reading(state && state.v2h_wh, 'Wh', 2));
    show('house-power', reading(demand, 'W'));
    show('house-energy', 'Session energy ' + reading(state && state.consumption_wh, 'Wh', 2));
    show('grid-power', reading(state && state.net_consumption_w, 'W'));

    const [lineOne, lineTwo] = lcdLines(state);
    show('lcd-line-one', lineOne);
    show('lcd-line-two', lineTwo);
    const display = state && state.display_status;
    show('lcd-status', display === 'detected' ? 'LCD detected · message preview' :
      display === 'not_detected' ? 'LCD not detected · expected message' :
        display === 'disabled' ? 'LCD disabled · expected message' : 'LCD probe unavailable');
    const fan = state ? bool(state.fan_on) : null;
    show('fan', fan === null ? DASH : fan ? 'On' : 'Off');
    show('leds', state ? LED[state.system_status] || DASH : DASH);
    show('vehicle', present === null ? DASH : present ? 'Present' : 'Away');
    show('scenario', state ? SCENARIOS[state.scenario] : DASH);
    show('hardware-transfer', flow === 'v2h' ? 'Discharging' : flow === 'h2v' ? 'Charging' : state ? 'Idle' : DASH);

    show('command', pending ? (pending.deliveryFailed ? 'RPC delivery reported an error. Waiting for device telemetry…'
      : 'Waiting for telemetry confirmation…') : notice ? notice.text :
      !state ? 'Controls are available after a fresh House C snapshot.' :
        !targetConfigured ? 'House C control target is not configured.' :
          self.ctx.isEdit || self.ctx.isPreview ? 'Exit edit or preview mode to send commands.' :
            !self.ctx.defaultSubscription || !self.ctx.defaultSubscription.rpcEnabled ? 'RPC target is unavailable.' :
              'Controls use the latest confirmed House C state.');
    fields.command.dataset.tone = notice && !pending ? notice.tone : 'muted';
    renderEv(now);
  }

  function sendEv(action) {
    const [method, command] = vehicleControls[action];
    const now = Date.now();
    const request = {
      action, device: evDeviceId(evRpc), after: Math.max(now, evFrame?.time ?? 0), expires: now + CONFIRM_MS
    };
    if (evDelivery) evDelivery.unsubscribe();
    evPending = request;
    evNotice = null;
    if (action === 'ev-start') evNeedsReset = true;
    render();
    const fail = () => {
      if (!alive || evPending !== request) return;
      finishEv('No Arduino acknowledgement. Check EV state before sending another command.', 'warn');
      render();
    };
    try {
      // The second RPC subscription resolves ev-car independently of the House C control API.
      evDelivery = evRpc.sendTwoWayCommand(method, null, RPC_TIMEOUT_MS, false, undefined, 0)
        .subscribe({
          next(body) {
            if (!alive || evPending !== request) return;
            if (Date.now() >= request.expires) {
              render();
              return;
            }
            if (typeof body?.error === 'string') {
              finishEv('EV RPC error · ' + body.error, 'warn');
            } else if (body?.result?.command === command && body.result.ack === 'accepted' &&
                       (action !== 'ev-status' || vehicleValues(body.result.telemetry))) {
              request.accepted = true;
            } else {
              fail();
              return;
            }
            render();
          },
          error: fail,
          complete() {
            if (!request.accepted) fail();
          }
        });
    } catch (error) {
      fail();
    }
  }

  function send(action, state) {
    const [method, parameter, label, matches] = controls[action];
    const resultKey = method === 'setScenario' ? 'scenario' : method === 'setVehiclePresent' ? 'car_present'
      : method === 'resetSimulation' ? 'ev_soc' : 'simulation_status';
    const request = {
      action, label, matches, scenario: state.scenario, resultKey, before: state,
      previousStatusTime: frame.samples.command_status?.time ?? frame.time,
      previousResultTime: frame.samples[resultKey]?.time ?? frame.time,
      previousSystemTime: frame.time, previousSimulationTime: frame.samples.simulation_status.time,
      expires: Date.now() + CONFIRM_MS
    };
    pending = request;
    notice = null;
    render();
    const fail = () => {
      if (!alive || pending !== request) return;
      request.deliveryFailed = true;
      render();
    };
    try {
      if (delivery) delivery.unsubscribe();
      delivery = self.ctx.controlApi.sendOneWayCommand(method, parameter, RPC_TIMEOUT_MS, false)
        .subscribe({ next: render, error: fail });
    } catch (error) {
      fail();
    }
  }

  function onClick(event) {
    const button = event.target.closest('button[data-action]');
    if (!button || !root.contains(button) || button.disabled) return;
    const action = button.dataset.action;
    if (Object.hasOwn(vehicleControls, action)) {
      if (evAllowed(action, liveEv(Date.now()))) sendEv(action);
      return;
    }
    const state = liveState(Date.now());
    if (action === 'cancel-reset') {
      confirmScenario = null;
      render();
      buttons.reset.focus();
    } else if (action === 'confirm-reset') {
      if (allowed('reset', state) && state.scenario === confirmScenario) {
        confirmScenario = null;
        send('reset', state);
      }
    } else if (Object.hasOwn(controls, action) && allowed(action, state) && !confirmScenario) {
      if (action === 'reset' && state.simulation_status !== 'uninitialized') {
        confirmScenario = state.scenario;
        render();
        buttons['cancel-reset'].focus();
      } else {
        send(action, state);
      }
    }
  }

  function addSubscription(options, ready, unavailable) {
    const request = self.ctx.subscriptionApi.createSubscription(options, true).subscribe({
      next(subscription) {
        if (!alive) {
          self.ctx.subscriptionApi.removeSubscription(subscription.id);
          return;
        }
        subscriptionIds.push(subscription.id);
        ready(subscription);
      },
      error: unavailable
    });
    subscriptionRequests.push(request);
  }

  function subscribeTo(source, receive) {
    if (!source) return;
    const onData = subscription => {
      if (alive) {
        receive(subscription.data, subscription);
        render();
      }
    };
    const unavailable = () => {
      if (alive) {
        receive([]);
        render();
      }
    };
    addSubscription({
      type: 'latest', datasources: [JSON.parse(JSON.stringify(source))], singleEntity: true,
      useDashboardTimewindow: false,
      callbacks: { onDataUpdated: onData, onDataUpdateError: unavailable }
    }, onData, unavailable);
  }

  function subscribeEvControls(ev) {
    const unavailable = () => {
      if (!alive) return;
      evRpc = null;
      render();
    };
    addSubscription({
      type: 'rpc', targetDevice: { type: 'entity', entityAliasId: ev.entityAliasId },
      callbacks: { rpcStateChanged: render }
    }, subscription => {
      evRpc = subscription;
      render();
    }, unavailable);
  }

  function fitLayout() {
    if (!alive || !root) return;
    const width = root.clientWidth;
    root.toggleAttribute('data-narrow', width <= 850);
    root.toggleAttribute('data-stacked', width <= 660);
    root.toggleAttribute('data-compact', width <= 430);
  }

  self.typeParameters = () => ({ singleEntity: true, processNoDataByWidget: true, previewWidth: '960px', previewHeight: '760px' });

  self.onInit = () => {
    root = self.ctx.$container[0].querySelector('.hc-panel');
    if (!root) return;
    alive = true;
    fields = Object.fromEntries([...root.querySelectorAll('[data-field]')].map(element => [element.dataset.field, element]));
    buttons = Object.fromEntries([...root.querySelectorAll('[data-action]')].map(element => [element.dataset.action, element]));
    parts = Object.fromEntries([...root.querySelectorAll('[data-part]')].map(element => [element.dataset.part, element]));
    subscriptionRequests = [];
    subscriptionIds = [];
    gateway = null;
    frame = pending = notice = confirmScenario = delivery = null;
    evFrame = evRpc = evDelivery = evPending = evNotice = null;
    evNeedsReset = false;
    const config = self.ctx.widget.config;
    const [house, monitor, ev] = config.datasources || [];
    targetConfigured = !!(house && config.targetDevice && house.entityAliasId &&
      house.entityAliasId === config.targetDevice.entityAliasId && (!monitor || monitor.entityAliasId !== house.entityAliasId));
    root.addEventListener('click', onClick);
    subscribeTo(house, data => { frame = readFrame(data); });
    subscribeTo(monitor, data => { gateway = bool(latestSamples(data).active?.value); });
    if (ev?.entityAliasId && ev.entityAliasId !== house?.entityAliasId && ev.entityAliasId !== monitor?.entityAliasId) {
      subscribeTo(ev, (data, subscription) => { evFrame = readEvFrame(data, subscription); });
      subscribeEvControls(ev);
    }
    timer = setInterval(render, 1000);
    fitLayout();
    render();
  };
  self.onResize = fitLayout;
  self.onEditModeChanged = render;
  self.onDestroy = () => {
    if (!alive) return;
    alive = false;
    root.removeEventListener('click', onClick);
    clearInterval(timer);
    if (delivery) delivery.unsubscribe();
    if (evDelivery) evDelivery.unsubscribe();
    subscriptionRequests.forEach(request => request.unsubscribe());
    subscriptionIds.forEach(id => self.ctx.subscriptionApi.removeSubscription(id));
  };
})();
