'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const source = fs.readFileSync(
  path.join(__dirname, '..', 'main', 'webgui', 'core', 'assets.js'), 'utf8');
const start = source.indexOf('let sdAssetDatabasePromise = null;');
const end = source.indexOf('function isSafeAssetName', start);
assert.notEqual(start, -1, 'persistent theme asset cache is present');
assert.ok(end > start, 'theme asset reader follows the persistent cache helpers');
const cacheSource = source.slice(start, end);
const visibilityFunction = source.match(
  /function setAssetCacheRefreshVisible\(visible\) \{[\s\S]*?\n\}/);
assert.ok(visibilityFunction, 'asset refresh button visibility has a dedicated helper');
const selectedThemeStart = source.indexOf('async function applySelectedSdTheme(name) {');
const loadCompanionAssetsStart = source.indexOf('async function loadCompanionAssets()', selectedThemeStart);
assert.ok(selectedThemeStart >= 0 && loadCompanionAssetsStart > selectedThemeStart,
  'selected theme loading function is present');
const selectedThemeSource = source.slice(selectedThemeStart, loadCompanionAssetsStart);
assert.match(source, /sdAssetsReady = true;\s*setAssetCacheRefreshVisible\(false\);/,
  'the refresh button is hidden after all SD assets load successfully');
assert.match(selectedThemeSource, /loader\.classList\.remove\('hidden'\);\s*setAssetCacheRefreshVisible\(true\);[\s\S]{0,150}?updateAssetLoadProgress/,
  'the refresh button becomes available while another theme loads');
assert.match(source, /if \(failures\.length\) \{[\s\S]*?setAssetCacheRefreshVisible\(true\);/,
  'the refresh button remains available when SD assets are incomplete');
assert.match(source, /catch \(error\) \{\s*if \(!isCurrent\(\)\) return false;\s*setAssetCacheRefreshVisible\(true\);[\s\S]*?SD resources are unavailable or unsupported;/,
  'the refresh button remains available when SD asset loading fails');

const refreshButton = {hidden: false};
const setRefreshButtonVisible = new Function(
  'byId', `${visibilityFunction[0]}; return setAssetCacheRefreshVisible;`,
)(() => ({classList: {toggle: (_, hidden) => refreshButton.hidden = hidden}}));
setRefreshButtonVisible(false);
assert.equal(refreshButton.hidden, true, 'the helper hides the button after success');
setRefreshButtonVisible(true);
assert.equal(refreshButton.hidden, false, 'the helper shows the button for recovery');

function makeIndexedDB(records) {
  const database = {
    objectStoreNames: {contains: () => true},
    transaction() {
      const transaction = {};
      transaction.objectStore = () => ({
        get(key) {
          const request = {};
          queueMicrotask(() => {
            request.result = records.get(key);
            request.onsuccess?.();
          });
          return request;
        },
        put(record) {
          records.set(record.path, record);
          queueMicrotask(() => transaction.oncomplete?.());
        },
        delete(key) {
          records.delete(key);
          queueMicrotask(() => transaction.oncomplete?.());
        },
        clear() {
          records.clear();
          queueMicrotask(() => transaction.oncomplete?.());
        },
      });
      return transaction;
    },
  };
  return {
    open() {
      const request = {};
      queueMicrotask(() => {
        request.result = database;
        request.onupgradeneeded?.();
        request.onsuccess?.();
      });
      return request;
    },
  };
}

function makeAssetReader(indexedDB, fetchAsset) {
  const assetLoader = {dataset: {}};
  const reader = new Function(
    'window', 'Blob', 'byId', 'sdAssetCache', 'sdAssetLoadGeneration', 'authToken',
    'sdAssetTransferQueue', 'sdRequest', 'SD_ASSET_TIMEOUT_MS', 'SD_ASSET_MAX_BYTES',
    `${cacheSource}; return {readCompanionAsset, clearPersistedCompanionAssetCache};`,
  )(
    {indexedDB}, Blob, () => assetLoader, new Map(), 1, 'test-session-token', Promise.resolve(),
    fetchAsset, 30000, 8 * 1024 * 1024,
  );
  return {...reader, assetLoader};
}

async function testPersistentCacheAvoidsRepeatedSdReads() {
  const records = new Map();
  const indexedDB = makeIndexedDB(records);
  const path = 'companion/theme/dipstick/index.json';
  let fetchCount = 0;
  let firstPage;
  const fetchAsset = async () => {
    fetchCount++;
    assert.equal(firstPage.assetLoader.dataset.sdFetch, 'true', 'the overlay is active during an SD read');
    return new Blob(['{"format":"dipstick-companion-theme-index-v1"}']);
  };

  firstPage = makeAssetReader(indexedDB, fetchAsset);
  assert.deepEqual(await firstPage.readCompanionAsset(path, 'json'), {
    format: 'dipstick-companion-theme-index-v1',
  });
  assert.equal(fetchCount, 1, 'first use reads the asset from SD');
  assert.equal(firstPage.assetLoader.dataset.sdFetch, undefined, 'the overlay clears after an SD read');

  const refreshedPage = makeAssetReader(indexedDB, async () => {
    fetchCount++;
    throw new Error('SD should not be read for a persisted asset');
  });
  assert.deepEqual(await refreshedPage.readCompanionAsset(path, 'json'), {
    format: 'dipstick-companion-theme-index-v1',
  });
  assert.equal(fetchCount, 1, 'page refresh reuses the saved browser copy');
  assert.equal(refreshedPage.assetLoader.dataset.sdFetch, undefined, 'a persisted cache hit does not show the overlay');
}

async function testInvalidCacheIsDiscardedAndReloaded() {
  const records = new Map();
  const indexedDB = makeIndexedDB(records);
  const path = 'companion/fonts/fonts.json';
  records.set(path, {path, blob: new Blob(['not valid JSON'])});
  let fetchCount = 0;
  const reader = makeAssetReader(indexedDB, async () => {
    fetchCount++;
    return new Blob(['{"format":"dipstick-companion-font-index-v1"}']);
  });

  assert.deepEqual(await reader.readCompanionAsset(path, 'json'), {
    format: 'dipstick-companion-font-index-v1',
  });
  assert.equal(fetchCount, 1, 'invalid persisted data is replaced from SD');
  assert.equal(await records.get(path).blob.text(), '{"format":"dipstick-companion-font-index-v1"}');

  await reader.clearPersistedCompanionAssetCache();
  assert.equal(records.size, 0, 'manual refresh clears persisted browser assets');
}

async function testUnavailableIndexedDBFallsBackToSd() {
  let fetchCount = 0;
  const reader = makeAssetReader(undefined, async () => {
    fetchCount++;
    return new Blob(['theme css']);
  });
  assert.equal(await reader.readCompanionAsset('companion/theme.css', 'text'), 'theme css');
  assert.equal(fetchCount, 1, 'unsupported browser storage does not block SD loading');
}

(async () => {
  await testPersistentCacheAvoidsRepeatedSdReads();
  await testInvalidCacheIsDiscardedAndReloaded();
  await testUnavailableIndexedDBFallsBackToSd();
  process.stdout.write('WebGUI theme asset cache tests passed.\n');
})().catch(error => {
  process.stderr.write(`${error.stack || error}\n`);
  process.exitCode = 1;
});