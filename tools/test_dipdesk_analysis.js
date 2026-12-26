'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const html = fs.readFileSync(path.join(__dirname, '..', 'main', 'dipdesk.html'), 'utf8');
const startMarker = '/* DIPDESK_ANALYSIS_START */';
const endMarker = '/* DIPDESK_ANALYSIS_END */';
const start = html.indexOf(startMarker);
const end = html.indexOf(endMarker);
assert.notEqual(start, -1, 'DipDesk analysis helpers have a start marker');
assert.ok(end > start, 'DipDesk analysis helpers have an end marker');
const source = html.slice(start + startMarker.length, end);
const helpers = new Function(`${source}; return { dipdeskTrimHint, dipdeskVelocityFactor, dipdeskCableLengthM, dipdeskLengthMeters };`)();

const shorten = helpers.dipdeskTrimHint(14_000_000, 14_200_000, true, 13_500_000, 14_500_000);
assert.match(shorten.text, /^SHORTEN by about 1\.4%/);
const lengthen = helpers.dipdeskTrimHint(14_400_000, 14_200_000, true, 13_500_000, 14_500_000);
assert.match(lengthen.text, /^LENGTHEN by about 1\.4%/);
assert.equal(helpers.dipdeskTrimHint(14_200_000, 14_200_000, true, 13_500_000, 14_500_000).tone, 'good');
assert.match(helpers.dipdeskTrimHint(14_000_000, 14_200_000, false, 13_500_000, 14_500_000).text, /Not calibrated/);
assert.match(helpers.dipdeskTrimHint(14_000_000, 14_200_000, true, 14_100_000, 14_500_000).text, /outside the scanned range/);
assert.match(helpers.dipdeskTrimHint(0, 14_200_000, true, 13_500_000, 14_500_000).text, /No clear SWR dip/);

const roundTripDelayPs = 2 * 10 / (299_792_458 * 0.66) * 1e12;
assert.ok(Math.abs(helpers.dipdeskVelocityFactor(10, roundTripDelayPs) - 0.66) < 1e-10);
assert.ok(Math.abs(helpers.dipdeskCableLengthM(0.66, roundTripDelayPs) - 10) < 1e-9);
assert.ok(Math.abs(helpers.dipdeskLengthMeters(10, 'ft') - 3.048) < 1e-12);
assert.equal(helpers.dipdeskLengthMeters(0, 'm'), null);
assert.equal(helpers.dipdeskVelocityFactor(10, 0), null);
assert.equal(helpers.dipdeskCableLengthM(1.01, roundTripDelayPs), null);

process.stdout.write('DipDesk analysis helper tests passed.\n');