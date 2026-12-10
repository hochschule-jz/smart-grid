import { readFile, writeFile } from 'node:fs/promises';

const check = process.argv.includes('--check');
const read = async path => (await readFile(new URL(path, import.meta.url), 'utf8')).replace(/\r\n/g, '\n');
const readJson = async path => JSON.parse(await read(path));
const controlFqn = 'smart_grid.house_c_controls';
const houseId = 'c3000000-0000-4000-8000-000000000001';
const gatewayId = 'c3000000-0000-4000-8000-000000000002';
const evId = 'c3000000-0000-4000-8000-000000000003';
const panelHeight = 22;
const teal = '#047E70';
const blue = '#2857B0';
const orange = '#B45D16';
const slate = '#526E87';
const title = 'House C · Energy Management';

const producer = await readJson('../../../thingsboard/dashboards/house_a_producer.json');
const storage = await readJson('../../../thingsboard/dashboards/house_b_storage.json');
const lineTemplate = Object.values(producer.configuration.widgets).find(widget => widget.typeFullFqn === 'system.time_series_chart');
const stateTemplate = Object.values(storage.configuration.widgets).find(widget => widget.typeFullFqn === 'system.state_chart');

const houseKeys = [
  'system_status', 'simulation_status', 'scenario', 'car_present', 'energy_mode', 'charge_w', 'discharge_w',
  'command_status', 'command_reason', 'vehicle_presence_source', 'blocked_reason', 'display_status', 'fan_on',
  'ev_soc', 'ev_capacity_wh', 'transferred_wh', 'h2v_wh', 'v2h_wh', 'consumption_w', 'consumption_wh', 'net_consumption_w'
];

function dataKey(name, label = name, color = teal, units = null, decimals = null, type = 'timeseries') {
  return { name, type, label, color, units, decimals, settings: {} };
}

function datasource(entityAliasId, dataKeys) {
  return { type: 'entity', name: '', entityAliasId, dataKeys };
}

function alias(id, name, label) {
  return { id, alias: label, filter: { type: 'entityName', resolveMultiple: false, entityType: 'DEVICE', entityNameFilter: name } };
}

const controlConfig = {
  title: 'House C operating panel',
  showTitle: false,
  backgroundColor: 'transparent',
  padding: '0',
  margin: '0',
  dropShadow: false,
  enableFullscreen: true,
  mobileHeight: 25,
  actions: {},
  settings: {},
  targetDevice: { type: 'entity', entityAliasId: houseId },
  datasources: [
    datasource(houseId, houseKeys.map(name => dataKey(name))),
    datasource(gatewayId, [dataKey('active', 'Gateway activity', slate, null, null, 'attribute')]),
    datasource(evId, ['state', 'line', 'left', 'right', 'reason'].map(name => dataKey(name)))
  ]
};

const controlType = {
  fqn: controlFqn,
  name: 'House C operating panel',
  description: 'House C energy controls, simulated energy flow and physical EV control.',
  tags: ['smart grid', 'house c'],
  deprecated: false,
  descriptor: {
    type: 'rpc',
    sizeX: 24,
    sizeY: panelHeight,
    resources: [],
    templateHtml: await read('../widgets/house_c_controls/panel.html'),
    templateCss: await read('../widgets/house_c_controls/panel.css'),
    controllerScript: await read('../widgets/house_c_controls/panel.js'),
    settingsForm: [],
    dataKeySettingsForm: [],
    hasBasicMode: false,
    defaultConfig: JSON.stringify({
      title: 'House C operating panel', showTitle: false, backgroundColor: 'transparent',
      padding: '0', margin: '0', dropShadow: false, settings: {}, actions: {}
    })
  },
  resources: []
};

const baseWidgetConfig = {
  showTitle: true, backgroundColor: '#FFFFFF', color: '#122335', borderRadius: '12px',
  titleColor: '#122335', dropShadow: false, enableFullscreen: true, useDashboardTimewindow: true,
  displayTimewindow: false, padding: '8px', actions: {}
};

function chartConfig(template, label, keys, units) {
  const config = { ...structuredClone(template.config), ...baseWidgetConfig, title: label };
  const seriesTemplate = template.config.datasources[0].dataKeys[0];
  config.datasources = [datasource(houseId, keys.map((key, index) => ({
    ...structuredClone(seriesTemplate), ...key,
    _hash: index + 1,
    settings: structuredClone(seriesTemplate.settings)
  })))];
  config.mobileHeight = 5;
  config.units = units;
  config.decimals = units === 'Wh' ? 1 : 0;
  config.settings.showLegend = true;
  Object.assign(config.settings.legendConfig, { showMin: false, showMax: false, showAvg: false, showTotal: false, showLatest: false });
  return config;
}

function line(label, units, maximum, keys, pointsOnly = false) {
  const config = chartConfig(lineTemplate, label, keys, units);
  const axis = config.settings.yAxes.default;
  Object.assign(axis, { units, label: units, decimals: units === 'Wh' ? 1 : 0 });
  axis.min.value = 0;
  if (maximum === null) delete axis.max;
  else axis.max.value = maximum;
  for (const key of config.datasources[0].dataKeys) {
    Object.assign(key.settings.lineSettings, {
      showLine: !pointsOnly, showPoints: pointsOnly, pointSize: 5, lineWidth: 2,
      fillAreaSettings: { type: 'none', opacity: 0 }
    });
  }
  if (pointsOnly) {
    config.titleTooltip = 'Each point is a firmware counter snapshot. Reset or restart begins a new count. Points are never joined across those boundaries.';
  }
  return config;
}

function states(label, key, values) {
  const config = chartConfig(stateTemplate, label, [key], null);
  Object.assign(config.settings.yAxes.default, { min: 0, max: values.length - 1 });
  config.settings.states = values.map(([sourceValue, display], value) =>
    ({ label: display, value, sourceType: 'constant', sourceValue }));
  config.settings.showLegend = false;
  config.titleTooltip = 'Firmware state readings shown at ThingsBoard timestamps.';
  return config;
}

const eventTable = {
  ...baseWidgetConfig,
  title: 'Operational samples',
  titleTooltip: 'Raw telemetry shows observed presence, scenario and status. Repeated rows can be periodic snapshots.',
  mobileHeight: 6,
  datasources: [datasource(houseId, [
    ['car_present', 'Vehicle'],
    ['scenario', 'Scenario'],
    ['system_status', 'House state'],
    ['simulation_status', 'Simulation'],
    ['energy_mode', 'Flow'],
    ['blocked_reason', 'Interlock'],
    ['command_status', 'Command result'],
    ['command_reason', 'Command reason']
  ].map(([name, label]) => ({
    ...dataKey(name, label, slate), usePostProcessing: true,
    postFuncBody: name === 'car_present'
      ? "return value === true || value === 'true' ? 'Present' : value === false || value === 'false' ? 'Away' : '—';"
      : "if (value == null || value === '') return '—'; var s = String(value); return s === 'h2v' || s === 'v2h' ? s.toUpperCase() : s.charAt(0).toUpperCase() + s.slice(1).replace(/_/g, ' ');"
  })))],
  settings: { showTimestamp: true, displayPagination: true, defaultPageSize: 10, enableSearch: true, enableStickyHeader: true }
};

const roles = [
  ['tenant.' + controlFqn, 'rpc', 0, 0, 24, panelHeight, controlConfig],
  ['system.time_series_chart', 'timeseries', panelHeight, 0, 12, 6, line('EV state of charge · simulated', '%', 100, [
    dataKey('ev_soc', 'EV SOC', teal, '%', 1)
  ])],
  ['system.time_series_chart', 'timeseries', panelHeight, 12, 12, 6, line('EV transfer power · simulated', 'W', 10, [
    dataKey('charge_w', 'H2V charge', blue, 'W', 1), dataKey('discharge_w', 'V2H discharge', teal, 'W', 1)
  ])],
  ['system.time_series_chart', 'timeseries', panelHeight + 6, 0, 12, 6, line('Household and grid demand · simulated', 'W', 18, [
    dataKey('consumption_w', 'Household', orange, 'W', 1), dataKey('net_consumption_w', 'Net grid', slate, 'W', 1)
  ])],
  ['system.time_series_chart', 'timeseries', panelHeight + 6, 12, 12, 6, line('Session energy snapshots · simulated', 'Wh', null, [
    dataKey('transferred_wh', 'Total transferred', '#4E3D8C', 'Wh', 2),
    dataKey('h2v_wh', 'H2V energy', blue, 'Wh', 2),
    dataKey('v2h_wh', 'V2H energy', teal, 'Wh', 2),
    dataKey('consumption_wh', 'Household energy', orange, 'Wh', 2)
  ], true)],
  ['system.state_chart', 'timeseries', panelHeight + 12, 0, 12, 6, states('Energy mode history', dataKey('energy_mode', 'Energy mode'), [
    ['idle', 'Idle'], ['h2v', 'H2V'], ['v2h', 'V2H']
  ])],
  ['system.state_chart', 'timeseries', panelHeight + 12, 12, 12, 6, states('Simulation state history', dataKey('simulation_status', 'Simulation', slate), [
    ['uninitialized', 'Uninitialized'], ['ready', 'Ready'], ['running', 'Running'], ['paused', 'Paused'],
    ['completed', 'Completed'], ['stopped', 'Stopped'], ['blocked', 'Blocked'], ['error', 'Error']
  ])],
  ['system.cards.timeseries_table', 'timeseries', panelHeight + 18, 0, 24, 8, eventTable]
];

const widgets = {};
const positions = {};
for (const [index, [typeFullFqn, type, row, col, sizeX, sizeY, config]] of roles.entries()) {
  const id = 'c3000000-0000-4000-8001-' + String(index + 1).padStart(12, '0');
  widgets[id] = { typeFullFqn, type, config, id, row, col, sizeX, sizeY };
  positions[id] = { row, col, sizeX, sizeY, mobileOrder: index + 1, resizable: true };
}

const dashboard = {
  title, name: title, image: null, mobileHide: false, mobileOrder: null, resources: [],
  configuration: {
    description: 'House C controls and telemetry for simulated bidirectional energy management and the physical EV.',
    widgets,
    states: {
      default: {
        name: title, root: true, layouts: {
          main: {
            widgets: positions,
            gridSettings: {
              backgroundColor: '#E8EFF5', color: '#122335', columns: 24, backgroundSizeMode: '100%',
              autoFillHeight: false, mobileAutoFillHeight: false, mobileRowHeight: 70, margin: 12, outerMargin: true,
              layoutType: 'default'
            }
          }
        }
      }
    },
    entityAliases: {
      [houseId]: alias(houseId, 'house-c-consumer', 'House C consumer'),
      [gatewayId]: alias(gatewayId, 'gateway-c', 'Gateway C activity'),
      [evId]: alias(evId, 'ev-car', 'EV vehicle')
    },
    filters: {},
    timewindow: structuredClone(producer.configuration.timewindow),
    settings: {
      ...producer.configuration.settings, showDashboardsSelect: false,
      showEntitiesSelect: false, showFilters: false, showUpdateDashboardImage: false
    }
  }
};

for (const [path, content] of [
  ['../widgets/house_c_controls.json', controlType],
  ['./house_c_consumer.json', dashboard]
]) {
  const output = JSON.stringify(content, null, 2) + '\n';
  if (check) {
    if (await read(path) !== output) throw new Error('Export is out of date: ' + path);
  } else {
    await writeFile(new URL(path, import.meta.url), output, 'utf8');
  }
}
