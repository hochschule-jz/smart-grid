// Builds smart_grid_balancing.json from the TBEL scripts in scripts/.
// Edit the scripts (balancing rules are at the top of scripts/balance.tbel), then run:
//   node thingsboard/rule-chains/build_rule_chain.mjs
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const script = (name) => readFileSync(join(here, 'scripts', name), 'utf8');

export const SETTLEMENT_ASSET = 'smart-grid';

// Every key the balancing reads back from the settlement asset.
export const STATE_KEYS = [
  'a_production_w', 'a_ts',
  'b_soc', 'b_mode', 'b_charge_w', 'b_discharge_w', 'b_ts',
  'c_consumption_w', 'c_car_present', 'c_simulation_status', 'c_scenario', 'c_ev_soc',
  'c_charge_w', 'c_discharge_w', 'c_ts',
  'ev_state', 'ev_ts',
  'cmd_b', 'cmd_b_ts', 'cmd_c', 'cmd_c_ts',
];

const pkg = 'org.thingsboard.rule.engine';
const tbel = (type, name, file, x, y) => ({
  type: `${pkg}.${type}`,
  name,
  configurationVersion: 0,
  configuration: { scriptLang: 'TBEL', tbelScript: script(file), jsScript: null },
  x, y,
});

const nodes = [
  tbel('filter.TbJsFilterNode', 'Is grid device', 'is_grid_device.tbel', 0, 0),
  tbel('transform.TbTransformMsgNode', 'Tag input (a_, b_, c_, ev_)', 'tag_input.tbel', 1, 0),
  {
    type: `${pkg}.transform.TbChangeOriginatorNode`,
    name: `To asset ${SETTLEMENT_ASSET}`,
    configurationVersion: 0,
    configuration: {
      originatorSource: 'ENTITY',
      entityType: 'ASSET',
      entityNamePattern: SETTLEMENT_ASSET,
      relationsQuery: {
        direction: 'FROM', maxLevel: 1, fetchLastLevelOnly: false,
        filters: [{ relationType: 'Contains', entityTypes: [], negate: false }],
      },
    },
    x: 2, y: 0,
  },
  {
    type: `${pkg}.telemetry.TbMsgTimeseriesNode`,
    name: 'Save inputs',
    configurationVersion: 1,
    configuration: { defaultTTL: 0, useServerTs: false, processingSettings: { type: 'ON_EVERY_MESSAGE' } },
    x: 3, y: -1,
  },
  {
    // Houses report independently, often at the same moment. Collapse each 1 s burst into one
    // balancing run (the last message), so two runs cannot both send the same command before the
    // first one is saved. The inputs of the other messages are already saved by "Save inputs".
    type: `${pkg}.deduplication.TbMsgDeduplicationNode`,
    name: 'One run per second',
    configurationVersion: 1,
    configuration: { interval: 1, strategy: 'LAST', outMsgType: null, maxPendingMsgs: 100, maxRetries: 3 },
    x: 3, y: 1,
  },
  {
    type: `${pkg}.metadata.TbGetAttributesNode`,
    name: 'Load grid state',
    configurationVersion: 1,
    configuration: {
      fetchTo: 'METADATA',
      clientAttributeNames: [],
      sharedAttributeNames: [],
      serverAttributeNames: ['balancing_enabled'],
      latestTsKeyNames: STATE_KEYS,
      tellFailureIfAbsent: false,
      getLatestValueWithTs: false,
    },
    x: 4, y: 1,
  },
  tbel('transform.TbTransformMsgNode', 'Balance', 'balance.tbel', 5, 1),
  tbel('transform.TbTransformMsgNode', 'Settlement values', 'to_settlement.tbel', 6, 0),
  {
    type: `${pkg}.telemetry.TbMsgTimeseriesNode`,
    name: 'Save settlement',
    configurationVersion: 1,
    configuration: { defaultTTL: 0, useServerTs: false, processingSettings: { type: 'ON_EVERY_MESSAGE' } },
    x: 7, y: 0,
  },
  tbel('filter.TbJsFilterNode', 'Has commands', 'has_commands.tbel', 6, 2),
  tbel('transform.TbTransformMsgNode', 'One RPC per command', 'to_rpc.tbel', 7, 2),
  {
    type: `${pkg}.transform.TbChangeOriginatorNode`,
    name: 'To target device',
    configurationVersion: 0,
    configuration: {
      originatorSource: 'ENTITY',
      entityType: 'DEVICE',
      entityNamePattern: '${targetDevice}',
      relationsQuery: {
        direction: 'FROM', maxLevel: 1, fetchLastLevelOnly: false,
        filters: [{ relationType: 'Contains', entityTypes: [], negate: false }],
      },
    },
    x: 8, y: 2,
  },
  {
    type: `${pkg}.rpc.TbSendRPCRequestNode`,
    name: 'Send RPC',
    configurationVersion: 0,
    configuration: { timeoutInSeconds: 10 },
    x: 9, y: 2,
  },
  {
    // A house that is offline cannot take the RPC; log it instead of failing (and retrying) the message.
    type: `${pkg}.action.TbLogNode`,
    name: 'Log RPC failure',
    configurationVersion: 0,
    configuration: {
      scriptLang: 'TBEL',
      tbelScript: "return 'RPC to ' + metadata.targetDevice + ' failed: ' + JSON.stringify(msg) + ' ' + metadata.error;",
      jsScript: null,
    },
    x: 9, y: 3.2,
  },
];

const index = Object.fromEntries(nodes.map((n, i) => [n.name, i]));
const link = (from, to, type) => ({ fromIndex: index[from], toIndex: index[to], type });
const connections = [
  link('Is grid device', 'Tag input (a_, b_, c_, ev_)', 'True'),
  link('Tag input (a_, b_, c_, ev_)', `To asset ${SETTLEMENT_ASSET}`, 'Success'),
  link(`To asset ${SETTLEMENT_ASSET}`, 'Save inputs', 'Success'),
  link(`To asset ${SETTLEMENT_ASSET}`, 'One run per second', 'Success'),
  link('One run per second', 'Load grid state', 'Success'),
  link('Load grid state', 'Balance', 'Success'),
  link('Balance', 'Settlement values', 'Success'),
  link('Settlement values', 'Save settlement', 'Success'),
  link('Balance', 'Has commands', 'Success'),
  link('Has commands', 'One RPC per command', 'True'),
  link('One RPC per command', 'To target device', 'Success'),
  link('To target device', 'Send RPC', 'Success'),
  link('To target device', 'Log RPC failure', 'Failure'),
  link('Send RPC', 'Log RPC failure', 'Failure'),
];

export const ruleChain = {
  ruleChain: {
    name: 'Smart Grid Balancing',
    type: 'CORE',
    firstRuleNodeId: null,
    root: false,
    debugMode: false,
    configuration: null,
    additionalInfo: {
      description: 'Balances house A (production), B (battery) and C (household + EV). Rules: top of the Balance node.',
    },
  },
  metadata: {
    version: null,
    firstNodeIndex: 0,
    nodes: nodes.map(({ x, y, ...n }) => ({
      debugSettings: null,
      singletonMode: false,
      queueName: null,
      ...n,
      additionalInfo: { description: '', layoutX: 300 + x * 260, layoutY: 250 + y * 130 },
    })),
    connections,
    ruleChainConnections: null,
  },
};

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const out = join(here, 'smart_grid_balancing.json');
  writeFileSync(out, JSON.stringify(ruleChain, null, 2) + '\n');
  console.log(`wrote ${out}`);
}
