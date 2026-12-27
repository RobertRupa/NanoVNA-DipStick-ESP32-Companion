'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const root = path.join(__dirname, '..');
const pages = [
  ['source', fs.readFileSync(path.join(root, 'main', 'dipdesk.html'), 'utf8')],
  ['SD package', fs.readFileSync(path.join(root, 'sdcard', 'companion', 'apps', 'dipdesk', 'index.html'), 'utf8')],
];
for (const [name, html] of pages) {
  assert.match(html, /const dipdeskBridgeMode=true;/,
    `${name} always uses the host bridge, even outside the expected iframe`);
  assert.doesNotMatch(html, /window\.sessionStorage/,
    `${name} never reads the WebGUI session storage`);
  assert.match(html,
    /api=async function\(path,method='GET',body,ms=30000\)\{const\[operation,payload\]=dipdeskBridgeOperation\(path,method,body\);return callDipdeskBridge\(operation,payload,ms\)\}/,
    `${name} routes device API operations through named host bridge requests`);
  assert.doesNotMatch(html, /if\(!dipdeskBridgeMode\)return embeddedApi/,
    `${name} has no standalone direct-API fallback`);
}
process.stdout.write('DipDesk bridge-only authentication tests passed.\n');