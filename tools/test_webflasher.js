const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

const html = fs.readFileSync('webflasher/index.html', 'utf8');
const script = html.slice(html.indexOf('    const releaseSelect'), html.indexOf('    const otaForm'));
const base = 'https://example.test/companion/';
const catalog = {build: {ref: 'main', commit: 'abcdef123456789', built_at: '2026-12-31'}, releases: [
  {tag: 'v0.5.1', manifest: 'releases/v0.5.1/manifest.json'},
  {tag: 'v0.1.3', manifest: 'releases/v0.1.3/manifest.json'},
]};

async function run(query, failure) {
  const events = {};
  const elements = {
    releaseSelect: {disabled: true, options: [], value: '', replaceChildren() { this.options = []; },
      appendChild(option) { this.options.push(option); }, addEventListener(name, callback) { events[name] = callback; }},
    releaseStatus: {},
    usbActivate: {disabled: true},
    usbInstaller: {setAttribute(key, value) { this[key] = value; }, removeAttribute(key) { delete this[key]; }},
    flasherBuild: {},
  };
  const fetch = async url => {
    if (failure === 'catalog' || (failure === 'manifest' && !url.pathname.endsWith('releases.json')))
      return {ok: false, status: 404};
    if (url.pathname.endsWith('releases.json')) return {ok: true, json: async () => catalog};
    const tag = url.pathname.split('/').at(-2);
    return {ok: true, json: async () => ({
      version: failure === 'mismatch' ? 'v0.0.0' : tag,
      builds: [{chipFamily: 'ESP32-C3', parts: [{offset: 0,
        path: failure === 'cross-origin' ? 'https://github.com/download.bin' : 'factory.bin'}]}],
    })};
  };
  const document = {baseURI: base, getElementById: id => elements[id], createElement: () => ({})};
  await vm.runInNewContext(script, {document, location: {href: base + query}, fetch, URL});
  return {elements, events};
}

(async () => {
  let {elements, events} = await run('');
  assert.equal(elements.usbActivate.disabled, false);
  assert.equal(elements.usbInstaller.manifest, base + 'releases/v0.5.1/manifest.json');
  assert.match(elements.flasherBuild.textContent, /abcdef123456/);
  elements.releaseSelect.value = 'v0.1.3';
  await events.change();
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(elements.usbInstaller.manifest, base + 'releases/v0.1.3/manifest.json');
  ({elements} = await run('?release=v0.1.3'));
  assert.equal(elements.usbInstaller.manifest, base + 'releases/v0.1.3/manifest.json');
  for (const failure of ['catalog', 'manifest', 'mismatch', 'cross-origin']) {
    ({elements} = await run('', failure));
    assert.equal(elements.usbActivate.disabled, true, failure);
    assert.equal(elements.usbInstaller.manifest, undefined, failure);
  }
  ({elements} = await run('?release=v99.0'));
  assert.equal(elements.usbActivate.disabled, true);
  assert.equal(elements.releaseSelect.disabled, false);
  console.log('WebFlasher selection, build ID, failures and explicit release: PASS');
})().catch(error => { console.error(error); process.exitCode = 1; });
