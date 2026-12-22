// Builds smart_grid_overview.json, the shared dashboard for the combined use case.
// Widget templates are taken from the house A and B dashboards so all dashboards look the same.
//
//   node thingsboard/dashboards/build_smart_grid_dashboard.mjs           write the JSON
//   node thingsboard/dashboards/build_smart_grid_dashboard.mjs --check   fail if the JSON is out of date
import { readFile, writeFile } from 'node:fs/promises';

const check = process.argv.includes('--check');
const here = path => new URL(path, import.meta.url);
const readJson = async path => JSON.parse((await readFile(here(path), 'utf8')).replace(/\r\n/g, '\n'));
const clone = value => JSON.parse(JSON.stringify(value));

const producer = await readJson('./house_a_producer.json');
const storage = await readJson('./house_b_storage.json');
const templateOf = (dashboard, fqn) => {
  const widget = Object.values(dashboard.configuration.widgets).find(w => w.typeFullFqn === fqn);
  if (!widget) throw new Error(`template ${fqn} not found`);
  return widget;
};
const T = {
  markdown: templateOf(storage, 'system.cards.markdown_card'),
  value: templateOf(storage, 'system.cards.value_card'),
  battery: templateOf(storage, 'system.battery_level'),
  chart: templateOf(storage, 'system.time_series_chart'),
  state: templateOf(storage, 'system.state_chart')
};

const TITLE = 'Smart Grid · Overview';
const C = {
  sun: '#F59E0B', battery: '#16A34A', house: '#7C3AED', ev: '#0891B2', grid: '#DC2626', export: '#2563EB', slate: '#64748B'
};

// ---- entity aliases ------------------------------------------------------------------------------
const A = {
  grid: '5a000000-0000-4000-8000-000000000001',
  a: '5a000000-0000-4000-8000-00000000000a',
  b: '5a000000-0000-4000-8000-00000000000b',
  c: '5a000000-0000-4000-8000-00000000000c',
  car: '5a000000-0000-4000-8000-00000000000e'
};
const alias = (id, label, entityType, name) => ({
  id, alias: label, filter: { type: 'entityName', resolveMultiple: false, entityType, entityNameFilter: name }
});
const entityAliases = {
  [A.grid]: alias(A.grid, 'Smart grid settlement', 'ASSET', 'smart-grid'),
  [A.a]: alias(A.a, 'House A producer', 'DEVICE', 'house-a-producer'),
  [A.b]: alias(A.b, 'House B storage', 'DEVICE', 'house-b-storage'),
  [A.c]: alias(A.c, 'House C consumer', 'DEVICE', 'house-c-consumer'),
  [A.car]: alias(A.car, 'EV car', 'DEVICE', 'ev-car')
};

// ---- helpers -------------------------------------------------------------------------------------
function key(name, label = name, color = C.slate, units = null, decimals = null) {
  return {
    name, type: 'timeseries', label, color, settings: {}, _hash: 0.5, aggregationType: null,
    units, decimals, funcBody: null, usePostProcessing: null, postFuncBody: null
  };
}
const datasource = (aliasId, dataKeys) => ({
  type: 'entity', name: '', entityAliasId: aliasId, dataKeys, alarmFilterConfig: { statusList: ['ACTIVE'] }
});

let counter = 0;
const widgets = {};
const layout = {};
function place(widget, col, row, sizeX, sizeY) {
  counter += 1;
  const id = `5a000000-0000-4000-8001-${String(counter).padStart(12, '0')}`;
  widget.id = id;
  Object.assign(widget, { row, col, sizeX, sizeY });
  widgets[id] = widget;
  layout[id] = { sizeX, sizeY, row, col, mobileOrder: counter, resizable: true };
}

// Markdown/HTML card. `fn` is the body of markdownTextFunction(data, ctx); data[i] holds the latest
// values of datasource i, keyed by the data key label (= key name here).
function markdown(title, sources, fn, css) {
  const w = clone(T.markdown);
  w.config.title = title;
  w.config.datasources = sources;
  w.config.backgroundColor = '#FFFFFF';
  w.config.padding = '0px';
  w.config.settings = {
    useMarkdownTextFunction: true, markdownTextPattern: '', markdownTextFunction: fn,
    applyDefaultMarkdownStyle: false, markdownCss: css
  };
  return w;
}

function valueCard(aliasId, name, label, icon, color, units = 'W', decimals = 1) {
  const w = clone(T.value);
  w.config.title = label;
  w.config.units = units;
  w.config.decimals = decimals;
  w.config.datasources = [datasource(aliasId, [key(name, label, color, units, decimals)])];
  w.config.settings.layout = 'horizontal';
  w.config.settings.icon = icon;
  w.config.settings.iconColor = { type: 'constant', color };
  return w;
}

function batteryCard(aliasId, name, label, icon) {
  const w = clone(T.battery);
  w.config.title = label;
  w.config.titleIcon = icon;
  w.config.datasources = [datasource(aliasId, [key(name, label, C.battery, '%', 1)])];
  return w;
}

function seriesKey(name, label, color, units, yAxisId, { step = false, fill = false } = {}) {
  const base = templateOf(storage, 'system.time_series_chart').config.datasources[0].dataKeys;
  const k = clone(base.find(dk => dk.units === units) || base[0]);
  Object.assign(k, { name, label, color, units, decimals: units === '%' ? 1 : 1 });
  k.settings.yAxisId = yAxisId;
  k.settings.lineSettings.step = step;
  k.settings.lineSettings.smooth = !step;
  k.settings.lineSettings.fillAreaSettings.type = fill ? 'gradient' : 'none';
  return k;
}

function chart(title, aliasId, keys, yAxes) {
  const w = clone(T.chart);
  w.config.title = title;
  w.config.datasources = [datasource(aliasId, keys)];
  const proto = Object.values(w.config.settings.yAxes)[0];
  w.config.settings.yAxes = {};
  yAxes.forEach(([id, units, position, min, max], order) => {
    w.config.settings.yAxes[id] = { ...clone(proto), id, units, position, order, min, max, label: '', decimals: 0 };
  });
  w.config.settings.showLegend = true;
  w.config.settings.thresholds = [];
  return w;
}

function stateChart(title, aliasId, name, label, color, states) {
  const w = clone(T.state);
  w.config.title = title;
  const k = clone(w.config.datasources[0].dataKeys[0]);
  Object.assign(k, { name, label, color });
  w.config.datasources = [datasource(aliasId, [k])];
  w.config.settings.states = states;
  return w;
}

// ---- offline marking ------------------------------------------------------------------------------
// A widget redraws only when new data arrives, so a house that goes silent would keep looking live.
// Each marked element therefore gets a CSS animation that switches it to its offline look as soon as
// the last message is STALE_MS old, with no redraw needed. STALE_MS matches staleMs in balance.tbel.
const STALE_MS = 30000;
// JS for the card functions: offlineIn(ts) = animation delay until the element counts as offline.
const offlineFn = `function offlineIn(ts) {
  var t = Number(ts);
  var left = t > 0 ? t + ${STALE_MS} - Date.now() : 0;
  return 'animation-delay:' + (left > 0 ? left : 0) + 'ms';
}
`;

// ---- 1. header -----------------------------------------------------------------------------------
const headerFn = `${offlineFn}var d = (data && data.length) ? data[0] : {};
var names = [['a_ts', 'House A'], ['b_ts', 'House B'], ['c_ts', 'House C'], ['ev_ts', 'EV car']];
var chips = '';
for (var i = 0; i < names.length; i++) {
  chips += '<span class="sg-chip" style="' + offlineIn(d[names[i][0]]) + '"><span class="sg-dot"></span>' + names[i][1] + '</span>';
}
var enabled = d.balancing_enabled === undefined || d.balancing_enabled === '' || String(d.balancing_enabled) === 'true';
var mode = enabled ? '<span class="sg-pill auto">Balancing active</span>' : '<span class="sg-pill paused">Balancing paused</span>';
var g = Number(d.grid_w);
var gridText = isNaN(g) ? '–' : (g > 0 ? 'Importing ' + g.toFixed(1) + ' W' : (g < 0 ? 'Exporting ' + (-g).toFixed(1) + ' W' : 'Balanced'));
var gridColor = isNaN(g) || g === 0 ? '${C.slate}' : (g > 0 ? '${C.grid}' : '${C.export}');
return '<div class="sg">' +
  '<div><div class="sg-title">Smart Grid <span class="sg-sep">·</span> Overview</div>' +
  '<div class="sg-sub">House A produces · House B stores · House C consumes · EV car charges and feeds back</div></div>' +
  '<div class="sg-right"><div class="sg-chips">' + chips + '</div>' + mode +
  '<div class="sg-grid" style="color:' + gridColor + '">' + gridText + '</div></div></div>';`;
const headerCss = `.sg { display:flex; align-items:center; justify-content:space-between; height:100%; padding:0 24px;
  box-sizing:border-box; font-family:Roboto, sans-serif; gap:4px 16px; flex-wrap:wrap; align-content:center; }
.sg-title { font-size:24px; font-weight:600; color:rgba(15,23,42,0.9); letter-spacing:-0.2px; }
.sg-sep { color:${C.sun}; }
.sg-sub { font-size:13px; color:rgba(15,23,42,0.54); margin-top:2px; }
.sg-right { display:flex; align-items:center; gap:6px 16px; flex-wrap:wrap; }
.sg-chips { display:flex; gap:6px; flex-wrap:wrap; }
.sg-chip { display:inline-flex; align-items:center; gap:6px; padding:4px 10px; border-radius:999px; font-size:12px; font-weight:500; }
.sg-chip { background:rgba(22,163,74,0.12); color:#15803D; animation:sg-chip-off 1ms linear forwards; }
@keyframes sg-chip-off { to { background:rgba(148,163,184,0.16); color:#64748B; } }
.sg-dot { width:8px; height:8px; border-radius:50%; background:currentColor; }
.sg-pill { padding:6px 12px; border-radius:999px; font-size:13px; font-weight:600; }
.sg-pill.auto { background:rgba(37,99,235,0.1); color:#1D4ED8; }
.sg-pill.paused { background:rgba(245,158,11,0.14); color:#B45309; }
.sg-grid { font-size:18px; font-weight:600; min-width:150px; text-align:right; }`;
place(markdown('Smart grid header', [datasource(A.grid, ['a_ts', 'b_ts', 'c_ts', 'ev_ts', 'balancing_enabled', 'grid_w'].map(n => key(n)))], headerFn, headerCss), 0, 0, 24, 3);

// ---- 2. energy flow ------------------------------------------------------------------------------
const flowKeys = ['production_w', 'household_w', 'grid_w', 'b_soc', 'b_charge_w', 'b_discharge_w', 'c_ev_soc',
  'c_charge_w', 'c_discharge_w', 'c_car_present', 'ev_state', 'battery_plan', 'ev_plan', 'a_ts', 'b_ts', 'c_ts', 'ev_ts'];
const flowFn = `${offlineFn}var d = (data && data.length) ? data[0] : {};
function n(v) { var x = Number(v); return isNaN(x) ? 0 : x; }
function w(v) { return Math.abs(v).toFixed(1) + ' W'; }
function pct(v) { var x = Number(v); return (v === undefined || v === '' || isNaN(x) || x < 0) ? '–' : x.toFixed(0) + ' %'; }
var prod = n(d.production_w), load = n(d.household_w), grid = n(d.grid_w);
var batt = n(d.b_charge_w) - n(d.b_discharge_w);
var ev = n(d.c_charge_w) - n(d.c_discharge_w);
var parked = String(d.c_car_present) === 'true';
var col = { sun:'${C.sun}', batt:'${C.battery}', house:'${C.house}', ev:'${C.ev}', imp:'${C.grid}', exp:'${C.export}', idle:'#CBD5E1' };
// One line between a node and the hub. dir 1 = towards the hub, -1 = away from it, 0 = no flow.
function link(id, x1, y1, x2, y2, value, dir, color, lx, ly) {
  var active = dir !== 0 && Math.abs(value) >= 0.05;
  var c = active ? color : col.idle;
  var cls = active ? (dir > 0 ? 'flow in' : 'flow out') : 'flow';
  return '<line x1="' + x1 + '" y1="' + y1 + '" x2="' + x2 + '" y2="' + y2 + '" stroke="' + c + '" class="' + cls + '"/>' +
    '<text x="' + lx + '" y="' + ly + '" class="lbl" fill="' + (active ? c : '#94A3B8') + '">' + (active ? w(value) : '0 W') + '</text>';
}
function node(x, y, color, icon, title, line1, line2, ts) {
  return '<g' + (ts === null ? '' : ' class="node" style="' + offlineIn(ts) + '"') + '><circle cx="' + x + '" cy="' + y + '" r="38" fill="#fff" stroke="' + color + '" stroke-width="3"/>' +
    '<text x="' + x + '" y="' + (y + 9) + '" class="ico">' + icon + '</text>' +
    '<text x="' + x + '" y="' + (y + 58) + '" class="ttl">' + title + '</text>' +
    '<text x="' + x + '" y="' + (y + 76) + '" class="sub">' + line1 + '</text>' +
    (line2 ? '<text x="' + x + '" y="' + (y + 92) + '" class="sub">' + line2 + '</text>' : '') + '</g>';
}
var hx = 360, hy = 175;
var svg = '<svg viewBox="0 0 720 390" class="sg-flow" preserveAspectRatio="xMidYMid meet">';
svg += link('a', 110, 70, hx, hy, prod, prod > 0 ? 1 : 0, col.sun, 225, 100);
svg += link('g', 610, 70, hx, hy, grid, grid > 0 ? 1 : (grid < 0 ? -1 : 0), grid >= 0 ? col.imp : col.exp, 495, 100);
svg += link('b', 110, 270, hx, hy, batt, batt > 0 ? -1 : (batt < 0 ? 1 : 0), col.batt, 205, 258);
svg += link('c', 360, 290, hx, hy, load, load > 0 ? -1 : 0, col.house, 398, 238);
svg += link('e', 610, 270, hx, hy, ev, ev > 0 ? -1 : (ev < 0 ? 1 : 0), col.ev, 515, 258);
svg += '<circle cx="' + hx + '" cy="' + hy + '" r="22" fill="#0F172A"/><text x="' + hx + '" y="' + (hy + 5) + '" class="hub">⚡</text>';
svg += node(110, 70, col.sun, '☀', 'House A', 'produces ' + w(prod), '', d.a_ts);
svg += node(610, 70, grid >= 0 ? col.imp : col.exp, '⌁', 'Grid', grid > 0.05 ? 'import ' + w(grid) : (grid < -0.05 ? 'export ' + w(grid) : 'balanced'), '', null);
svg += node(110, 270, col.batt, '▮', 'House B', 'battery ' + pct(d.b_soc), 'plan: ' + (d.battery_plan || '–'), d.b_ts);
svg += node(360, 290, col.house, '⌂', 'House C', 'uses ' + w(load), '', d.c_ts);
svg += node(610, 270, col.ev, '🚗', 'EV car', (parked ? 'parked · ' : (d.ev_state ? String(d.ev_state).toLowerCase() + ' · ' : '')) + pct(d.c_ev_soc), 'plan: ' + (d.ev_plan || '–'), d.ev_ts);
svg += '</svg>';
return '<div class="sg-wrap">' + svg + '</div>';`;
const flowCss = `.sg-wrap { width:100%; height:100%; display:flex; align-items:center; justify-content:center; padding:8px; box-sizing:border-box; }
.sg-flow { width:100%; height:100%; font-family:Roboto, sans-serif; }
.sg-flow .flow { stroke-width:4; stroke-linecap:round; stroke-dasharray:10 8; }
.sg-flow .flow.in { animation:sg-in 1s linear infinite; }
.sg-flow .flow.out { animation:sg-out 1s linear infinite; }
@keyframes sg-in { from { stroke-dashoffset:18; } to { stroke-dashoffset:0; } }
@keyframes sg-out { from { stroke-dashoffset:0; } to { stroke-dashoffset:18; } }
.sg-flow .lbl { font-size:15px; font-weight:600; text-anchor:middle; }
.sg-flow .ico { font-size:26px; text-anchor:middle; fill:#0F172A; }
.sg-flow .hub { font-size:18px; text-anchor:middle; }
.sg-flow .ttl { font-size:15px; font-weight:600; text-anchor:middle; fill:rgba(15,23,42,0.9); }
.sg-flow .sub { font-size:13px; text-anchor:middle; fill:rgba(15,23,42,0.6); }
.sg-flow .node { animation:sg-node-off 1ms linear forwards; }
@keyframes sg-node-off { to { opacity:0.4; } }`;
const flow = markdown('Energy flow', [datasource(A.grid, flowKeys.map(n => key(n)))], flowFn, flowCss);
flow.config.showTitle = true;
flow.config.titleIcon = 'mdi:transmission-tower';
flow.config.showTitleIcon = true;
flow.config.dropShadow = true;
place(flow, 0, 3, 14, 10);

// ---- 3. key figures ------------------------------------------------------------------------------
place(valueCard(A.grid, 'grid_import_w', 'Grid import', 'mdi:transmission-tower-import', C.grid), 14, 3, 5, 3);
place(valueCard(A.grid, 'grid_export_w', 'Grid export', 'mdi:transmission-tower-export', C.export), 19, 3, 5, 3);
place(valueCard(A.grid, 'production_w', 'Production (A)', 'mdi:solar-power', C.sun), 14, 6, 5, 3);
place(valueCard(A.grid, 'household_w', 'Household (C)', 'mdi:home-lightning-bolt', C.house), 19, 6, 5, 3);
place(batteryCard(A.grid, 'b_soc', 'House B battery', 'mdi:home-battery'), 14, 9, 5, 4);
place(batteryCard(A.grid, 'c_ev_soc', 'EV battery', 'mdi:car-electric'), 19, 9, 5, 4);

// ---- 4. one card per house, read directly from the devices --------------------------------------
const cardCss = `.hc { height:100%; padding:14px 16px; box-sizing:border-box; font-family:Roboto, sans-serif; display:flex; flex-direction:column; gap:8px; }
.hc-head { display:flex; align-items:center; justify-content:space-between; }
.hc-title { font-size:16px; font-weight:600; color:rgba(15,23,42,0.9); }
.hc-tag { display:grid; justify-items:end; }
.hc-tag > span { grid-area:1 / 1; }
.hc-off { opacity:0; color:#475569; background:rgba(148,163,184,0.25); animation:hc-show 1ms linear forwards; }
.hc-on { animation:hc-hide 1ms linear forwards; }
.hc-rows { display:flex; flex-direction:column; gap:8px; animation:hc-dim 1ms linear forwards; }
@keyframes hc-show { to { opacity:1; } }
@keyframes hc-hide { to { opacity:0; } }
@keyframes hc-dim { to { opacity:0.4; } }
.hc-role { font-size:12px; font-weight:600; padding:3px 9px; border-radius:999px; }
.hc-row { display:flex; justify-content:space-between; font-size:13px; color:rgba(15,23,42,0.6); border-bottom:1px solid rgba(15,23,42,0.06); padding-bottom:4px; }
.hc-row b { color:rgba(15,23,42,0.87); font-weight:600; }
.hc-empty { color:#94A3B8; font-size:13px; }`;
function houseCard(title, role, color, aliasId, rows) {
  const keys = [...new Set(rows.flatMap(r => r[1]))];
  const fn = `${offlineFn}var d = (data && data.length) ? data[0] : {};
function v(k) { var x = d[k]; return (x === undefined || x === null || x === '') ? null : x; }
function num(k, unit, dec) { var x = Number(v(k)); return v(k) === null || isNaN(x) ? '–' : x.toFixed(dec) + unit; }
function txt(k) { return v(k) === null ? '–' : String(v(k)); }
var keys = ${JSON.stringify(keys)};
var any = keys.some(function (k) { return v(k) !== null; });
// Newest update of the shown keys ("<key>|ts" is set by ThingsBoard).
var last = Math.max.apply(null, keys.map(function (k) { return Number(d[k + '|ts']) || 0; }));
var off = offlineIn(last);
var html = '<div class="hc"><div class="hc-head"><span class="hc-title">${title}</span>' +
  '<span class="hc-tag"><span class="hc-role hc-on" style="color:${color};background:${color}1F;' + (any ? off : 'animation:none') + '">${role}</span>' +
  (any ? '<span class="hc-role hc-off" style="' + off + '" title="Last data: ' + new Date(last).toLocaleString() + '">Offline</span>' : '') + '</span></div>';
if (!any) { return html + '<div class="hc-empty">No data from the device yet</div></div>'; }
html += '<div class="hc-rows" style="' + off + '">';
${rows.map(r => `html += '<div class="hc-row"><span>${r[0]}</span><b>' + (${r[2]}) + '</b></div>';`).join('\n')}
return html + '</div></div>';`;
  const w = markdown(title, [datasource(aliasId, keys.map(n => key(n)))], fn, cardCss);
  w.config.dropShadow = true;
  return w;
}
place(houseCard('House A', 'Producer', C.sun, A.a, [
  ['Production', ['production_w'], "num('production_w', ' W', 1)"],
  ['Light sensor', ['light'], "num('light', '', 0)"],
  ['LED', ['led_on', 'led_mode'], "(txt('led_on') === 'true' ? 'on' : (txt('led_on') === 'false' ? 'off' : '–')) + ' · ' + txt('led_mode')"]
]), 0, 13, 6, 4);
place(houseCard('House B', 'Storage', C.battery, A.b, [
  ['State of charge', ['soc'], "num('soc', ' %', 1)"],
  ['Mode', ['mode'], "txt('mode')"],
  ['Charging', ['charge_w'], "num('charge_w', ' W', 1)"],
  ['Discharging', ['discharge_w'], "num('discharge_w', ' W', 1)"]
]), 6, 13, 6, 4);
place(houseCard('House C', 'Consumer', C.house, A.c, [
  ['Household load', ['consumption_w'], "num('consumption_w', ' W', 1)"],
  ['Car present', ['car_present'], "txt('car_present') === 'true' ? 'yes' : (txt('car_present') === 'false' ? 'no' : '–')"],
  ['Session', ['simulation_status', 'scenario'], "txt('simulation_status') + ' · ' + txt('scenario')"],
  ['EV charge / feed', ['charge_w', 'discharge_w'], "num('charge_w', ' W', 1) + ' / ' + num('discharge_w', ' W', 1)"]
]), 12, 13, 6, 4);
place(houseCard('EV car', 'Vehicle', C.ev, A.car, [
  ['State', ['state'], "txt('state')"],
  ['Reason', ['reason'], "txt('reason')"],
  ['Motors L / R', ['left', 'right'], "txt('left') + ' / ' + txt('right')"]
]), 18, 13, 6, 4);

// ---- 5. history ----------------------------------------------------------------------------------
place(chart('Power flows', A.grid, [
  seriesKey('production_w', 'Production (A)', C.sun, 'W', 'default', { fill: true }),
  seriesKey('household_w', 'Household (C)', C.house, 'W', 'default'),
  seriesKey('grid_w', 'Grid (+ import / − export)', C.grid, 'W', 'default', { step: true }),
  seriesKey('b_charge_w', 'Battery charging', C.battery, 'W', 'default', { step: true }),
  seriesKey('b_discharge_w', 'Battery discharging', '#65A30D', 'W', 'default', { step: true }),
  seriesKey('c_charge_w', 'EV charging', C.ev, 'W', 'default', { step: true }),
  seriesKey('c_discharge_w', 'EV feeding the house', '#0E7490', 'W', 'default', { step: true })
], [['default', 'W', 'left', null, null]]), 0, 17, 16, 7);
place(chart('State of charge', A.grid, [
  seriesKey('b_soc', 'House B battery', C.battery, '%', 'default', { fill: true }),
  seriesKey('c_ev_soc', 'EV battery', C.ev, '%', 'default')
], [['default', '%', 'left', 0, 100]]), 16, 17, 8, 7);
const planStates = [
  { label: 'Discharge', value: -1, sourceType: 'constant', sourceValue: 'discharge' },
  { label: 'Idle', value: 0, sourceType: 'constant', sourceValue: 'idle' },
  { label: 'Charge', value: 1, sourceType: 'constant', sourceValue: 'charge' }
];
place(stateChart('House B decision', A.grid, 'battery_plan', 'Battery plan', C.battery, planStates), 0, 24, 12, 5);
place(stateChart('EV decision', A.grid, 'ev_plan', 'EV plan', C.ev, planStates), 12, 24, 12, 5);

// ---- dashboard -----------------------------------------------------------------------------------
const dashboard = {
  title: TITLE,
  name: TITLE,
  image: null,
  mobileHide: false,
  mobileOrder: null,
  resources: [],
  configuration: {
    description: 'Shared dashboard: all three houses, the EV car, the energy flow and the grid import/export that the Smart Grid Balancing rule chain writes to the asset smart-grid.',
    widgets,
    states: { default: { name: TITLE, root: true, layouts: { main: { widgets: layout, gridSettings: clone(storage.configuration.states.default.layouts.main.gridSettings ?? {}) } } } },
    entityAliases,
    filters: {},
    timewindow: clone(storage.configuration.timewindow),
    settings: clone(storage.configuration.settings)
  }
};

const out = JSON.stringify(dashboard, null, 2) + '\n';
const target = here('./smart_grid_overview.json');
if (check) {
  const current = await readFile(target, 'utf8').catch(() => '');
  if (current.replace(/\r\n/g, '\n') !== out) {
    console.error('smart_grid_overview.json is out of date: run node thingsboard/dashboards/build_smart_grid_dashboard.mjs');
    process.exit(1);
  }
  console.log('smart_grid_overview.json is up to date');
} else {
  await writeFile(target, out);
  console.log(`wrote ${target.pathname} (${Object.keys(widgets).length} widgets)`);
}
