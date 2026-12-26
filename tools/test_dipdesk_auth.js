'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const html = fs.readFileSync(path.join(__dirname, '..', 'main', 'dipdesk.html'), 'utf8');
const apiMatch = html.match(/async function api\([\s\S]*?\n(?=async function run\()/);
assert.ok(apiMatch, 'DipDesk API wrapper is present');

function makeApi(status, payload) {
  const removed = [];
  const redirects = [];
  const sessionStorage = {
    getItem: () => 'valid-looking-token',
    removeItem: key => removed.push(key),
  };
  const window = {location: {replace: destination => redirects.push(destination)}};
  const fetch = async () => ({
    ok: status >= 200 && status < 300,
    status,
    json: async () => payload,
  });
  const api = new Function(
    'sessionStorage', 'window', 'fetch', 'AbortController', 'setTimeout', 'clearTimeout',
    `${apiMatch[0].trim()}; return api;`,
  )(sessionStorage, window, fetch, AbortController, setTimeout, clearTimeout);
  return {api, removed, redirects};
}

async function main() {
  const expired = makeApi(401, {error: 'unauthorized'});
  await assert.rejects(expired.api('/api/v1/status'), /session expired/i);
  assert.deepEqual(expired.removed, ['dipstick-token']);
  assert.deepEqual(expired.redirects, ['/']);

  const forbidden = makeApi(403, {error: 'forbidden'});
  await assert.rejects(forbidden.api('/api/v1/status'), /forbidden/i);
  assert.deepEqual(forbidden.removed, []);
  assert.deepEqual(forbidden.redirects, []);

  const success = makeApi(200, {state: 'ready'});
  assert.deepEqual(await success.api('/api/v1/status'), {state: 'ready'});
  assert.deepEqual(success.removed, []);
  assert.deepEqual(success.redirects, []);
  process.stdout.write('DipDesk authentication tests passed.\n');
}

main().catch(error => {
  process.stderr.write(`${error.stack}\n`);
  process.exitCode = 1;
});