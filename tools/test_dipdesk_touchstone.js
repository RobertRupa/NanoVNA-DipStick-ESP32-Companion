'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const html = fs.readFileSync(path.join(__dirname, '..', 'main', 'dipdesk.html'), 'utf8');
const start = html.indexOf('/* DIPDESK_TOUCHSTONE_PARSER_START */');
const end = html.indexOf('/* DIPDESK_TOUCHSTONE_PARSER_END */');
assert.notEqual(start, -1, 'Touchstone parser start marker exists');
assert.ok(end > start, 'Touchstone parser end marker exists');
const source = html.slice(start + '/* DIPDESK_TOUCHSTONE_PARSER_START */'.length, end);
const parseTouchstone = new Function(`${source}; return parseTouchstone;`)();

const ri = parseTouchstone('# MHz S RI R 50\n1 0.5 -0.25\n2 0 0.5\n', 'antenna.s1p');
assert.equal(ri.ports, 1);
assert.equal(ri.points[0].frequency_hz, 1_000_000);
assert.equal(ri.points[0].gamma_re, 0.5);
assert.equal(ri.points[0].gamma_im, -0.25);

const ma = parseTouchstone('# kHz S MA R 75\n1000 0.5 180 0.25 90 0.1 0 0.2 45\n2000 0.4 0 0.2 0 0.1 0 0.3 0\n', 'line.s2p');
assert.equal(ma.reference_ohms, 75);
assert.equal(ma.points[0].frequency_hz, 1_000_000);
assert.ok(Math.abs(ma.points[0].gamma_re + 0.5) < 1e-12);
assert.ok(Math.abs(ma.points[0].s21_im - 0.25) < 1e-12);
assert.ok(Math.abs(ma.points[0].s21_phase_deg - 90) < 1e-10);

const db = parseTouchstone('# GHz S DB R 50\n1 -6 0 -20 90 -30 0 -40 0\n2 -7 0 -21 0 -31 0 -41 0\n', 'filter.s2p');
assert.ok(Math.abs(db.points[0].s21_db + 20) < 1e-10);
assert.ok(Math.abs(db.points[0].s21_re) < 1e-12);
assert.ok(Math.abs(db.points[0].s21_im - 0.1) < 1e-12);
assert.ok(Math.abs(db.points[0].s21_phase_deg - 90) < 1e-10);

const wrappedPhase = parseTouchstone(
  '# MHz S RI R 50\n1 0 0 -0.984807753012208 0.17364817766693 0 0 0 0\n2 0 0 -0.984807753012208 -0.17364817766693 0 0 0 0\n',
  'phase.s2p');
assert.ok(Math.abs(wrappedPhase.points[0].s21_phase_deg - 170) < 1e-6);
assert.ok(Math.abs(wrappedPhase.points[1].s21_phase_deg - 190) < 1e-6);

assert.throws(() => parseTouchstone('# MHz S RI R 50\n1 0 0\n', 'bad.s1p'), /fewer than two samples/);
assert.throws(() => parseTouchstone('# MHz S RI R 50\n2 0 0\n1 0 0\n', 'bad.s1p'), /increasing/);
assert.throws(() => parseTouchstone('[Version] 2.0\n', 'bad.s1p'), /Touchstone 2.0/);
assert.throws(() => parseTouchstone('# MHz S RI R 50\n1 0 0\n2 0 0\n', 'bad.csv'), /\.s1p or \.s2p/);

process.stdout.write('Touchstone parser tests passed.\n');