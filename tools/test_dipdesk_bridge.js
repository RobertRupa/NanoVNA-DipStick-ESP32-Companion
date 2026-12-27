'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '..');
const dipdeskHtml = fs.readFileSync(path.join(root, 'main', 'dipdesk.html'), 'utf8');
const webguiHtml = fs.readFileSync(path.join(root, 'main', 'webgui', 'core', 'api.js'), 'utf8');

function extractBetween(source, startMarker, endMarker) {
  const start = source.indexOf(startMarker);
  const end = source.indexOf(endMarker, start);
  assert.notEqual(start, -1, `missing start marker: ${startMarker}`);
  assert.ok(end > start, `missing end marker: ${endMarker}`);
  return source.slice(start, end);
}

function makeDipDeskBridge(topLevel = false) {
  const sent = [];
  const embeddedCalls = [];
  let messageListener;
  const window = {};
  const parent = topLevel ? window : {postMessage: (message, targetOrigin) => sent.push({message, targetOrigin})};
  if (topLevel) window.postMessage = (message, targetOrigin) => sent.push({message, targetOrigin});
  window.parent = parent;
  window.sessionStorage = {};
  window.addEventListener = (type, listener) => {
    if (type === 'message') messageListener = listener;
  };
  const embeddedApi = async (...args) => {
    embeddedCalls.push(args);
    return {embedded: true};
  };
  const bridgeCode = extractBetween(
    dipdeskHtml,
    'const dipdeskBridgeMode=',
    'async function run(id,fn)',
  );
  const api = new Function(
    'window', 'api', 'URL', 'location', 'setTimeout', 'clearTimeout',
    `${bridgeCode}; return api;`,
  )(window, embeddedApi, URL,
    {href: 'https://device.invalid/api/v1/app-resources/dipdesk/index.html'},
    setTimeout, clearTimeout);
  return {api, parent, sent, embeddedCalls, get messageListener() { return messageListener; }};
}

function makeHostBridge(approve = true) {
  const calls = [];
  const prompts = [];
  const consents = new Set();
  const apps = [{id: 'dipdesk', name: 'DipDesk'}];
  const api = async (...args) => {
    calls.push(args);
    return {ok: true};
  };
  const window = {confirm: message => { prompts.push(message); return approve; }};
  const functions = extractBetween(
    webguiHtml,
    'function appBridgeHasOnlyKeys',
    "window.addEventListener('message', async event =>",
  );
  const factory = new Function(
    'byId', 'activeSdAppId', 'window', 'sdApplications', 'sdAppBridgeConsents',
    'api', 'H4_REQUEST_TIMEOUT_MS',
    `${functions}; return {appBridgeHasOnlyKeys, appBridgePost, confirmAppBridgeOperation, runAppBridgeOperation};`,
  );
  const frame = {contentWindow: {postMessage: (message, targetOrigin) => calls.push([message, targetOrigin])}};
  const host = factory(id => id === 'sdAppFrame' ? frame : null,
    'dipdesk', window, apps, consents, api, 190000);
  return {host, calls, prompts, frame, window};
}

async function testDipDeskMessagesContainOnlyNamedOperations() {
  const bridge = makeDipDeskBridge();
  const resultPromise = bridge.api('/api/v1/tune', 'POST', {frequency_hz: 145000000}, 5000);
  assert.equal(bridge.sent.length, 1);
  assert.deepEqual(bridge.sent[0].message, {
    channel: 'dipstick-app-v1',
    type: 'request',
    id: 'dipdesk-1',
    operation: 'h4.tune',
    payload: {frequency_hz: 145000000},
  });
  assert.equal(bridge.sent[0].targetOrigin, '*');
  assert.doesNotMatch(JSON.stringify(bridge.sent[0].message), /dipstick-token|valid-looking-token|Authorization/i);
  await bridge.messageListener({
    source: bridge.parent,
    origin: 'https://device.invalid',
    data: {channel: 'dipstick-app-v1', type: 'response', id: 'dipdesk-1', ok: true, result: {swr: 1.2}},
  });
  assert.deepEqual(await resultPromise, {swr: 1.2});

  await assert.rejects(bridge.api('https://example.invalid/api/v1/status'), /Unsupported device API request/);
  assert.equal(bridge.sent.length, 1, 'arbitrary URLs are never sent to the host');

  const savedPromise = bridge.api('/api/v1/results?compare=2&with=7');
  assert.equal(bridge.sent[1].message.operation, 'results.compare');
  assert.deepEqual(bridge.sent[1].message.payload, {sequence: 2, with_sequence: 7});
  await bridge.messageListener({
    source: bridge.parent,
    origin: 'https://device.invalid',
    data: {channel: 'dipstick-app-v1', type: 'response', id: 'dipdesk-2', ok: true, result: {results: []}},
  });
  assert.deepEqual(await savedPromise, {results: []});

  const standalone = makeDipDeskBridge(true);
  await assert.rejects(
    standalone.api('/api/v1/status', 'GET', undefined, 1),
    /host did not respond/i,
  );
  assert.equal(standalone.sent.length, 1, 'a page outside the sandbox still cannot use direct API transport');
  assert.equal(standalone.embeddedCalls.length, 0, 'device requests never fall back to direct API calls');
}

async function testHostValidatesOperationsAndRequiresConsent() {
  const bridge = makeHostBridge();
  const {runAppBridgeOperation} = bridge.host;
  await runAppBridgeOperation('device.status', {});
  assert.deepEqual(bridge.calls[0], ['/api/v1/status']);
  await runAppBridgeOperation('device.capabilities', {});
  assert.deepEqual(bridge.calls[1], ['/api/v1/capabilities']);
  await runAppBridgeOperation('h4.tune', {frequency_hz: 145000000});
  assert.equal(bridge.calls[2][0], '/api/v1/tune');

  await runAppBridgeOperation('h4.scan', {
    band_id: 3, region_id: 2, mode_id: 1, points: 51, start_hz: 14000000, stop_hz: 14350000,
  });
  await runAppBridgeOperation('h4.scan', {band_id: 3, region_id: 2, mode_id: 1, points: 51});
  assert.equal(bridge.prompts.filter(prompt => prompt.includes('run a NanoVNA-H4 sweep')).length, 1);
  assert.equal(bridge.calls[3][0], '/api/v1/scan');
  assert.equal(bridge.calls[3][3], 190000);
  await assert.rejects(runAppBridgeOperation('h4.tune', {frequency_hz: '145000000'}), /valid frequency/);
  await assert.rejects(runAppBridgeOperation('h4.scan', {
    band_id: 3, region_id: 2, mode_id: 1, points: 51, start_hz: 14350000, stop_hz: 14000000,
  }), /frequency limits/);

  await runAppBridgeOperation('measurement.filter', {start_hz: 14000000, stop_hz: 14300000, points: 51});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/filter');
  await runAppBridgeOperation('measurement.chart', {
    start_hz: 14000000, stop_hz: 14300000, points: 51, kind: 'loss',
  });
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/chart');
  await assert.rejects(runAppBridgeOperation('measurement.chart', {
    start_hz: 14000000, stop_hz: 14300000, points: 51, kind: 'arbitrary',
  }), /frequency range/);
  await runAppBridgeOperation('measurement.choke', {});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/choke');
  await runAppBridgeOperation('measurement.cable', {});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/cable');
  await runAppBridgeOperation('measurement.coax', {action: 'open'});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/coax');
  assert.ok(bridge.prompts.at(-1).includes('far end OPEN'));
  await assert.rejects(runAppBridgeOperation('measurement.coax', {action: 'open', url: '/api/v1/ota'}), /action must be open or short/);

  await runAppBridgeOperation('results.list', {});
  assert.deepEqual(bridge.calls.at(-1), ['/api/v1/results']);
  await runAppBridgeOperation('results.get', {sequence: 4});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/results?seq=4');
  await runAppBridgeOperation('results.compare', {sequence: 4, with_sequence: 9});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/results?compare=4&with=9');
  await runAppBridgeOperation('results.save', {action: 'save', confirm: true});
  assert.deepEqual(bridge.calls.at(-1), ['/api/v1/results', 'POST', {action: 'save', confirm: true}]);
  assert.ok(bridge.prompts.at(-1).includes('save the latest sweep'));
  await runAppBridgeOperation('results.delete', {sequence: 4});
  assert.equal(bridge.calls.at(-1)[0], '/api/v1/results?seq=4&confirm=true');
  assert.ok(bridge.prompts.at(-1).includes('delete a saved result 4'));
  await assert.rejects(runAppBridgeOperation('results.delete', {sequence: 4, confirm: true}), /sequence/);

  await runAppBridgeOperation('calibration.status', {});
  assert.deepEqual(bridge.calls.at(-1), ['/api/v1/calibration']);
  await runAppBridgeOperation('calibration.action', {action: 'begin', confirm: true, range: 3});
  assert.deepEqual(bridge.calls.at(-1), [
    '/api/v1/calibration', 'POST', {action: 'begin', confirm: true, range: 3}, 190000,
  ]);
  await assert.rejects(runAppBridgeOperation('calibration.action', {
    action: 'begin', confirm: true, range: 9,
  }), /valid action/);
  await assert.rejects(runAppBridgeOperation('device.status', {path: '/api/v1/ota'}), /no arguments/);
  await assert.rejects(runAppBridgeOperation('device.proxy', {url: '/api/v1/status'}), /Unsupported host operation/);
}

async function testHostDenialAndFrameSourceChecks() {
  const denied = makeHostBridge(false);
  await assert.rejects(denied.host.runAppBridgeOperation('results.delete', {sequence: 12}), /declined/);
  assert.equal(denied.calls.length, 0, 'a declined destructive action never reaches the API');

  const host = makeHostBridge();
  const listenerSource = extractBetween(
    webguiHtml,
    "window.addEventListener('message', async event =>",
    '\n\n    function h4Api',
  );
  let messageListener;
  const window = {addEventListener: (type, listener) => { if (type === 'message') messageListener = listener; }};
  const activeSource = host.frame.contentWindow;
  new Function(
    'window', 'byId', 'activeSdAppId', 'runAppBridgeOperation',
    'appBridgeHasOnlyKeys', 'appBridgePost',
    `${listenerSource}; return true;`,
  )(window, id => id === 'sdAppFrame' ? host.frame : null, 'dipdesk',
    async (operation, payload) => host.host.runAppBridgeOperation(operation, payload),
    host.host.appBridgeHasOnlyKeys,
    (source, message) => host.host.appBridgePost(source, message));

  await messageListener({source: {}, origin: 'null', data: {
    channel: 'dipstick-app-v1', type: 'request', id: 'wrong-source', operation: 'device.status', payload: {},
  }});
  await messageListener({source: activeSource, origin: 'https://device.invalid', data: {
    channel: 'dipstick-app-v1', type: 'request', id: 'wrong-origin', operation: 'device.status', payload: {},
  }});
  assert.equal(host.calls.length, 0);

  await messageListener({source: activeSource, origin: 'null', data: {
    channel: 'dipstick-app-v1', type: 'request', id: 'valid-1', operation: 'device.status', payload: {},
  }});
  assert.deepEqual(host.calls.at(-1)[0], {
    channel: 'dipstick-app-v1', type: 'response', id: 'valid-1', ok: true, result: {ok: true},
  });
  await messageListener({source: activeSource, origin: 'null', data: {
    channel: 'dipstick-app-v1', type: 'request', id: 'invalid-1', operation: 'device.status',
    payload: {}, url: '/api/v1/ota',
  }});
  assert.deepEqual(host.calls.at(-1)[0], {
    channel: 'dipstick-app-v1', type: 'response', id: 'invalid-1', ok: false,
    error: 'Invalid host bridge request.',
  });

  let publicAppListener;
  new Function(
    'window', 'byId', 'activeSdAppId', 'runAppBridgeOperation',
    'appBridgeHasOnlyKeys', 'appBridgePost',
    `${listenerSource}; return true;`,
  )({addEventListener: (type, listener) => { if (type === 'message') publicAppListener = listener; }},
    id => id === 'sdAppFrame' ? host.frame : null, 'wiki',
    async (operation, payload) => host.host.runAppBridgeOperation(operation, payload),
    host.host.appBridgeHasOnlyKeys,
    (source, message) => host.host.appBridgePost(source, message));
  const callsBeforePublicRequest = host.calls.length;
  await publicAppListener({source: activeSource, origin: 'null', data: {
    channel: 'dipstick-app-v1', type: 'request', id: 'public-app', operation: 'device.status', payload: {},
  }});
  assert.equal(host.calls.length, callsBeforePublicRequest, 'the host bridge is reserved for the protected DipDesk app');
}

async function main() {
  const inlineScripts = [...dipdeskHtml.matchAll(/<script>([\s\S]*?)<\/script>/g)];
  assert.ok(inlineScripts.length >= 2);
  for (const script of inlineScripts) new Function(script[1]);
  await testDipDeskMessagesContainOnlyNamedOperations();
  await testHostValidatesOperationsAndRequiresConsent();
  await testHostDenialAndFrameSourceChecks();
  process.stdout.write('DipDesk sandbox bridge tests passed.\n');
}

main().catch(error => {
  process.stderr.write(`${error.stack}\n`);
  process.exitCode = 1;
});