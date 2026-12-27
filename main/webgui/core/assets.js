let sdAssetDatabasePromise = null;

function openCompanionAssetDatabase() {
  let indexedDB;
  try {
    indexedDB = window.indexedDB;
  } catch (_) {
    return Promise.resolve(null);
  }
  if (!indexedDB) return Promise.resolve(null);
  if (!sdAssetDatabasePromise) {
    sdAssetDatabasePromise = new Promise(resolve => {
      let request;
      try {
        request = indexedDB.open('dipstick-companion-assets-v1', 1);
      } catch (_) {
        resolve(null);
        return;
      }
      request.onupgradeneeded = () => {
        const database = request.result;
        if (!database.objectStoreNames.contains('assets'))
          database.createObjectStore('assets', {keyPath: 'path'});
      };
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => resolve(null);
      request.onblocked = () => resolve(null);
    });
  }
  return sdAssetDatabasePromise;
}

function readPersistedCompanionAsset(path) {
  return openCompanionAssetDatabase().then(database => {
    if (!database) return null;
    return new Promise(resolve => {
      let request;
      try {
        request = database.transaction('assets', 'readonly').objectStore('assets').get(path);
      } catch (_) {
        resolve(null);
        return;
      }
      request.onsuccess = () => resolve(request.result?.blob instanceof Blob ? request.result.blob : null);
      request.onerror = () => resolve(null);
    });
  });
}

function updatePersistedCompanionAssets(update) {
  return openCompanionAssetDatabase().then(database => {
    if (!database) return;
    return new Promise(resolve => {
      let transaction;
      try {
        transaction = database.transaction('assets', 'readwrite');
        transaction.oncomplete = () => resolve();
        transaction.onerror = () => resolve();
        transaction.onabort = () => resolve();
        update(transaction.objectStore('assets'));
      } catch (_) {
        resolve();
      }
    });
  });
}

function persistCompanionAsset(path, blob) {
  return updatePersistedCompanionAssets(store => store.put({path, blob}));
}

function deletePersistedCompanionAsset(path) {
  return updatePersistedCompanionAssets(store => store.delete(path));
}

function clearPersistedCompanionAssetCache() {
  return updatePersistedCompanionAssets(store => store.clear());
}

function setAssetCacheRefreshVisible(visible) {
  byId('assetCacheRefresh').classList.toggle('hidden', !visible);
}

async function reloadCompanionAssetsFromSd() {
  const button = byId('assetCacheRefresh');
  if (!authToken || button.disabled) return;
  button.disabled = true;
  try {
    await clearPersistedCompanionAssetCache();
    clearCompanionAssetCache();
    await loadCompanionAssets();
  } finally {
    button.disabled = false;
  }
}

async function discardCompanionAsset(path) {
  sdAssetCache.delete(path);
  await deletePersistedCompanionAsset(path);
}

function clearCompanionAssetCache() {
      sdAssetLoadGeneration++;
      sdAssetLoadPromise = null;
      sdAssetsReady = false;
      setAssetCacheRefreshVisible(true);
      delete byId('assetLoader').dataset.sdFetch;
      sdAssetCache.clear();
      clearBitmapTypography();
      for (const font of sdBitmapFontImages.values()) URL.revokeObjectURL(font.objectUrl);
      sdBitmapFontImages.clear();
      sdThemeIndex = null;
      sdFontIndex = null;
      sdActiveFontVariant = null;
      sdActiveFontSet = null;
      sdActiveTheme = null;
      sdActiveThemeTokens = null;
      clearSdThemeOverrides();
      applyTheme(byId('themeSelect').value);
      byId('themeSelect').disabled = false;
      byId('assetLoader').classList.add('hidden');
      byId('assetRetry').classList.add('hidden');
    }

    function updateAssetLoadProgress(completed, total, message) {
      const progress = byId('assetLoadProgress');
      progress.max = Math.max(total, 1);
      progress.value = completed;
      byId('assetLoadStatus').textContent = `${message} (${completed}/${total})`;
    }

    function readCompanionAsset(path, kind = 'blob') {
      const cached = sdAssetCache.get(path);
      if (cached) return Promise.resolve(cached.value);
      const request = sdAssetTransferQueue.then(async () => {
        const queuedCache = sdAssetCache.get(path);
        if (queuedCache) return queuedCache.value;
        const generation = sdAssetLoadGeneration;
        const token = authToken;
        let blob = await readPersistedCompanionAsset(path);
        if (generation !== sdAssetLoadGeneration || token !== authToken)
          throw new Error('SD asset request belongs to an expired WebGUI session.');
        if (blob && (!blob.size || blob.size > SD_ASSET_MAX_BYTES)) {
          await discardCompanionAsset(path);
          blob = null;
        }

        const decode = async asset => {
          if (!asset.size || asset.size > SD_ASSET_MAX_BYTES)
            throw new Error(`${path} is empty or exceeds the 8 MiB resource limit.`);
          if (kind === 'json' && asset.size > 2 * 1024 * 1024)
            throw new Error(`${path} exceeds the 2 MiB JSON resource limit.`);
          let value = asset;
          if (kind === 'json') {
            value = JSON.parse(await asset.text());
            if (!value || typeof value !== 'object' || Array.isArray(value))
              throw new Error(`${path} must contain a JSON object.`);
          } else if (kind === 'text') {
            value = await asset.text();
            if (!value.trim()) throw new Error(`${path} is empty.`);
          } else if (kind === 'png') {
            const headerBytes = new Uint8Array(await asset.slice(0, 24).arrayBuffer());
            const header = new DataView(headerBytes.buffer, headerBytes.byteOffset, headerBytes.byteLength);
            const signature = [137, 80, 78, 71, 13, 10, 26, 10];
            if (headerBytes.length !== 24 || signature.some((byte, index) => headerBytes[index] !== byte) ||
                headerBytes[12] !== 73 || headerBytes[13] !== 72 ||
                headerBytes[14] !== 68 || headerBytes[15] !== 82 || header.getUint32(8) !== 13)
              throw new Error(`${path} is not a PNG atlas.`);
            const width = header.getUint32(16);
            const height = header.getUint32(20);
            if (!width || !height || width > 4096 || height > 4096 || width * height > 4194304)
              throw new Error(`${path} has unsafe atlas dimensions.`);
          }
          return value;
        };

        let value;
        if (blob) {
          try {
            value = await decode(blob);
          } catch (_) {
            await discardCompanionAsset(path);
            blob = null;
          }
        }
        if (!blob) {
          const loader = byId('assetLoader');
          loader.dataset.sdFetch = 'true';
          try {
            blob = await sdRequest(
              `/api/v1/sd/file?path=${encodeURIComponent(path)}`,
              {}, true, SD_ASSET_TIMEOUT_MS);
          } finally {
            delete loader.dataset.sdFetch;
          }
          if (generation !== sdAssetLoadGeneration || token !== authToken)
            throw new Error('SD asset request belongs to an expired WebGUI session.');
          value = await decode(blob);
          await persistCompanionAsset(path, blob);
        }
        sdAssetCache.set(path, {blob, value});
        return value;
      });
      sdAssetTransferQueue = request.then(() => undefined, () => undefined);
      return request;
    }

    function isSafeAssetName(value, pattern = /^[a-z0-9][a-z0-9._-]*$/i) {
      return typeof value === 'string' && pattern.test(value) && !value.includes('..');
    }

    function validateThemeIndex(index) {
      if (index.format !== 'dipstick-companion-theme-index-v1' ||
          !Array.isArray(index.themes) || index.themes.length !== 5)
        throw new Error('Unsupported or invalid DipStick theme index.');
      const ids = new Set();
      const names = new Set();
      const directories = new Set();
      for (const theme of index.themes) {
        if (!theme || !isSafeAssetName(theme.id) || !isSafeAssetName(theme.directory) ||
            typeof theme.name !== 'string' || !theme.name.trim() || ids.has(theme.id) ||
            names.has(theme.name.toLowerCase()) || directories.has(theme.directory))
          throw new Error('DipStick theme index contains an invalid entry.');
        ids.add(theme.id);
        names.add(theme.name.toLowerCase());
        directories.add(theme.directory);
      }
      if (['dt', 'night', 'day', 'phosphor', 'cb-safe'].some(id => !ids.has(id)))
        throw new Error('DipStick theme index does not contain the five supported profiles.');
    }

    function validateFontIndex(index) {
      if (index.format !== 'dipstick-companion-font-index-v1' ||
          !Array.isArray(index.variants) || index.variants.length !== 2)
        throw new Error('Unsupported or invalid bitmap font index.');
      const scales = new Set();
      const directories = new Set();
      for (const variant of index.variants) {
        if (!variant || !isSafeAssetName(variant.directory) ||
            !Number.isFinite(variant.displayScale) || variant.displayScale <= 0 ||
            !Number.isInteger(variant.fontCount) || variant.fontCount !== 9 ||
            scales.has(variant.displayScale) || directories.has(variant.directory))
          throw new Error('Bitmap font index contains an invalid variant.');
        scales.add(variant.displayScale);
        directories.add(variant.directory);
      }
      if (!scales.has(1) || !scales.has(1.5))
        throw new Error('Bitmap font index must contain the 1x and 1.5x variants.');
    }

    function validateThemeStylesheet(css) {
      if (typeof css !== 'string' || /\.dt-lcd|@import|url\s*\(/i.test(css))
        throw new Error('Theme stylesheet contains an unsupported LCD scope or external resource.');
      const root = css.match(/^\s*:root\s*\{([\s\S]*?)\}\s*$/);
      if (!root) throw new Error('Theme stylesheet must contain only global root color tokens.');
      const declarations = new Map();
      for (const entry of root[1].split(';').map(value => value.trim()).filter(Boolean)) {
        const match = entry.match(/^--([a-z][a-z0-9-]*)\s*:\s*(#[0-9a-f]{6})$/i);
        if (!match || declarations.has(match[1]))
          throw new Error('Theme stylesheet contains an invalid or duplicate global token.');
        declarations.set(match[1], match[2].toLowerCase());
      }
      return declarations;
    }

    function validateThemeDesignTokens(data, themeId) {
      const requiredColors = [
        'bg', 'panel', 'text', 'strong', 'muted', 'para', 'border', 'rule', 'accent',
        'accent_text', 'on_accent', 'good', 'warn', 'trace_color', 'band_fill', 'two_line'
      ];
      const requiredFamilies = [
        'huge', 'title', 'big', 'body', 'bodyb', 'small', 'smallb', 'star16', 'star24'
      ];
      const requiredRoles = ['body', 'heading', 'label', 'metric', 'compact'];
      const requiredSpacing = [
        'softKeyGap', 'softKeyInsetX', 'softKeyInsetTop', 'listTextLeft', 'pageInsetMin',
        'pageInsetMax', 'sectionGap', 'componentGap', 'controlPaddingX', 'controlPaddingY'
      ];
      if (data.format !== 'dipstick-companion-design-tokens-v2' || data.theme !== themeId ||
          !data.colors || Object.keys(data.colors).length !== requiredColors.length ||
          requiredColors.some(name => !data.colors[name]) ||
          requiredColors.some(name => !/^#[0-9a-f]{6}$/i.test(data.colors[name]?.css || '') ||
            !/^0x[0-9a-f]{4}$/i.test(data.colors[name]?.rgb565 || '')))
        throw new Error('Unsupported design token version or theme identifier.');
      const typography = data.typography;
      const familyNames = Object.values(typography?.families || {});
      if (!typography || !requiredFamilies.every(name =>
          typeof typography.families?.[name] === 'string' &&
          /^dt_font_[a-z0-9]+$/i.test(typography.families[name])) ||
          !typography.roles || Object.keys(typography.roles).length !== requiredRoles.length ||
          requiredRoles.some(role => !familyNames.includes(typography.roles[role])) ||
          typography.browserFallback !== 'system-ui, sans-serif')
        throw new Error('Theme typography roles or browser fallback are invalid.');
      if (!data.shape || !Number.isFinite(data.shape.cornerRadius) || data.shape.cornerRadius < 0 ||
          data.shape.cornerRadius > 32 ||
          !Number.isFinite(data.shape.outlineWidth) || data.shape.outlineWidth <= 0 ||
          data.shape.outlineWidth > 4 ||
          !Number.isFinite(data.shape.selectionBarWidth) || data.shape.selectionBarWidth <= 0 ||
          data.shape.selectionBarWidth > 24 ||
          !data.spacing || requiredSpacing.some(name =>
            !Number.isFinite(data.spacing[name]) || data.spacing[name] < 0 ||
            data.spacing[name] > 512) ||
          data.spacing.pageInsetMax < data.spacing.pageInsetMin)
        throw new Error('Theme shape or spacing tokens are invalid.');
    }

    function themeAssetTasks(theme) {
      const root = `companion/theme/dipstick/${theme.directory}`;
      return [
        {path: `${root}/theme.css`, kind: 'text', label: `${theme.name} theme stylesheet`,
          validate: css => validateThemeStylesheet(css)},
        {path: `${root}/theme.json`, kind: 'json', label: `${theme.name} theme metadata`,
          validate: data => {
            if (data.format !== 'dipstick-companion-theme-v1' ||
                data.id !== theme.id || data.name !== theme.name)
              throw new Error('Unsupported theme metadata version or identifier.');
          }},
        {path: `${root}/design-tokens.json`, kind: 'json', label: `${theme.name} design tokens`,
          validate: data => validateThemeDesignTokens(data, theme.id)},
        {path: `${root}/layout.json`, kind: 'json', label: `${theme.name} layout profile`,
          validate: data => {
            if (data.format !== 'dipstick-companion-layout-v2' ||
                data.theme !== theme.id || !Array.isArray(data.profiles) || !data.profiles.length ||
                !data.webgui || !Number.isFinite(data.webgui.contentMaxWidth) ||
                data.webgui.contentMaxWidth < 320 || data.webgui.contentMaxWidth > 4096 ||
                !Number.isFinite(data.webgui.mobileBreakpoint) ||
                data.webgui.mobileBreakpoint < 320 || data.webgui.mobileBreakpoint > 1600 ||
                !Number.isFinite(data.webgui.sectionGap) || data.webgui.sectionGap <= 0 ||
                data.webgui.sectionGap > 64 ||
                data.profiles.some(profile => !profile || typeof profile.id !== 'string' ||
                  !profile.layout || !Number.isFinite(profile.layout.width) ||
                  !Number.isFinite(profile.layout.height) || !Number.isFinite(profile.pixelScale)))
              throw new Error('Unsupported layout version or theme identifier.');
          }},
        {path: `${root}/screens.json`, kind: 'json', label: `${theme.name} view roles`,
          validate: data => {
            const requiredViews = ['measurements', 'h4', 'files', 'settings'];
            if (data.format !== 'dipstick-companion-screen-roles-v2' ||
                data.theme !== theme.id || !Array.isArray(data.views) ||
                data.views.length !== requiredViews.length ||
                requiredViews.some(id => !data.views.some(view => view?.id === id &&
                  typeof view.label === 'string' && view.label.trim() && view.label.length <= 40)))
              throw new Error('Unsupported or incomplete Companion view role definitions.');
          }},
        {path: `${root}/controls.json`, kind: 'json', label: `${theme.name} control definitions`,
          validate: data => {
            if (data.format !== 'dipstick-companion-controls-v2' ||
                data.theme !== theme.id || !data.components ||
                typeof data.components !== 'object' ||
                !Number.isInteger(data.components.softKeys?.maxCount) ||
                data.components.softKeys.maxCount < 1 || data.components.softKeys.maxCount > 5 ||
                data.webgui?.navigation?.mode !== 'responsive' ||
                !Number.isFinite(data.webgui.navigation.minHeight) ||
                data.webgui.navigation.minHeight < 24 || data.webgui.navigation.minHeight > 120 ||
                !Number.isFinite(data.webgui.card?.padding) ||
                data.webgui.card.padding < 0 || data.webgui.card.padding > 64 ||
                !Number.isFinite(data.webgui.card?.radius) ||
                data.webgui.card.radius < 0 || data.webgui.card.radius > 32 ||
                !Number.isFinite(data.webgui.button?.minHeight) ||
                data.webgui.button.minHeight < 24 || data.webgui.button.minHeight > 120 ||
                !Number.isFinite(data.webgui.button?.radius) ||
                data.webgui.button.radius < 0 || data.webgui.button.radius > 32 ||
                !Number.isFinite(data.webgui.field?.minHeight) ||
                data.webgui.field.minHeight < 24 || data.webgui.field.minHeight > 120 ||
                !Number.isFinite(data.webgui.field?.radius) ||
                data.webgui.field.radius < 0 || data.webgui.field.radius > 32 ||
                !Number.isFinite(data.webgui.table?.rowHeight) ||
                data.webgui.table.rowHeight < 20 || data.webgui.table.rowHeight > 96 ||
                data.webgui.card.variant !== 'outlined' ||
                data.webgui.button.variant !== 'high-contrast' ||
                data.webgui.table.separator !== 'rule')
              throw new Error('Unsupported control definition version or theme identifier.');
          }}
      ];
    }

    function findSdTheme(name) {
      if (!sdThemeIndex || typeof name !== 'string') return null;
      return sdThemeIndex.themes.find(theme =>
        theme.id === name.toLowerCase().replace(/ /g, '-') ||
        theme.name.toLowerCase() === name.toLowerCase()) || null;
    }

    function setThemeOptions(index) {
      const select = byId('themeSelect');
      const selectedName = select.value || localStorage.getItem('dipstick-theme') || index.themes[0].name;
      select.replaceChildren();
      for (const theme of index.themes) {
        const option = document.createElement('option');
        option.value = theme.name;
        option.textContent = theme.name;
        select.add(option);
      }
      select.value = index.themes.some(theme => theme.name.toLowerCase() === selectedName.toLowerCase())
        ? index.themes.find(theme => theme.name.toLowerCase() === selectedName.toLowerCase()).name
        : index.themes[0].name;
    }

    function applyEmbeddedThemeFallback(themeName, message) {
      clearBitmapTypography();
      clearSdThemeOverrides();
      sdActiveTheme = null;
      sdActiveThemeTokens = null;
      applyTheme(themeName);
      renderCompanionNavigation(null);
      byId('assetLoadStatus').textContent = message ||
        'Using the embedded fallback theme; browser text remains available.';
    }

    async function applySdTheme(theme) {
      const root = `companion/theme/dipstick/${theme.directory}`;
      const css = sdAssetCache.get(`${root}/theme.css`)?.value;
      const metadata = sdAssetCache.get(`${root}/theme.json`)?.value;
      const tokens = sdAssetCache.get(`${root}/design-tokens.json`)?.value;
      const layout = sdAssetCache.get(`${root}/layout.json`)?.value;
      const controls = sdAssetCache.get(`${root}/controls.json`)?.value;
      const screens = sdAssetCache.get(`${root}/screens.json`)?.value;
      if (!css || !metadata || metadata.id !== theme.id || !tokens || !layout || !controls || !screens)
        throw new Error('Theme stylesheet, metadata, tokens, layout, controls, or view roles are unavailable.');
      validateThemeDesignTokens(tokens, theme.id);
      const stylesheetTokens = validateThemeStylesheet(css);
      if (stylesheetTokens.size !== Object.keys(tokens.colors).length)
        throw new Error('Theme stylesheet has colors outside the validated design token set.');
      for (const [name, value] of Object.entries(tokens.colors)) {
        const cssName = name.replace(/_/g, '-');
        if (stylesheetTokens.get(cssName) !== value.css.toLowerCase())
          throw new Error(`Theme stylesheet does not match the ${name} design token.`);
      }
      let style = byId('sdThemeStyle');
      if (!style) {
        style = document.createElement('style');
        style.id = 'sdThemeStyle';
        document.head.append(style);
      }
      clearBitmapTypography();
      style.textContent = css;
      for (const [name, value] of Object.entries(tokens.colors))
        document.documentElement.style.setProperty(`--${name.replace(/_/g, '-')}`, value.css);
      for (const [name, value] of Object.entries(tokens.shape))
        document.documentElement.style.setProperty(
          `--${name.replace(/[A-Z]/g, letter => `-${letter.toLowerCase()}`)}`, `${value}px`);
      for (const [name, value] of Object.entries(tokens.spacing))
        document.documentElement.style.setProperty(
          `--${name.replace(/[A-Z]/g, letter => `-${letter.toLowerCase()}`)}`, `${value}px`);
      document.documentElement.style.setProperty('--content-max-width', `${layout.webgui.contentMaxWidth}px`);
      document.documentElement.style.setProperty('--mobile-breakpoint', `${layout.webgui.mobileBreakpoint}px`);
      document.documentElement.style.setProperty('--section-gap', `${layout.webgui.sectionGap}px`);
      document.documentElement.style.setProperty('--card-padding', `${controls.webgui.card.padding}px`);
      document.documentElement.style.setProperty('--card-radius', `${controls.webgui.card.radius}px`);
      document.documentElement.style.setProperty('--button-min-height', `${controls.webgui.button.minHeight}px`);
      document.documentElement.style.setProperty('--button-radius', `${controls.webgui.button.radius}px`);
      document.documentElement.style.setProperty('--field-min-height', `${controls.webgui.field.minHeight}px`);
      document.documentElement.style.setProperty('--field-radius', `${controls.webgui.field.radius}px`);
      document.documentElement.style.setProperty('--navigation-min-height', `${controls.webgui.navigation.minHeight}px`);
      document.documentElement.style.setProperty('--table-row-height', `${controls.webgui.table.rowHeight}px`);
      document.documentElement.style.setProperty('--font-family-body', tokens.typography.browserFallback);
      for (const [role, fontName] of Object.entries(tokens.typography.roles))
        document.documentElement.style.setProperty(`--font-atlas-${role}`, fontName);
      document.documentElement.dataset.designTheme = theme.id;
      document.documentElement.dataset.navigationMode = controls.webgui.navigation.mode;
      sdActiveTheme = theme;
      sdActiveThemeTokens = tokens;
      renderCompanionNavigation(screens);
      await applyBitmapTypography();
    }

    async function ensureThemeAssets(theme, onProgress = () => {}) {
      const tasks = themeAssetTasks(theme);
      let completed = 0;
      for (const task of tasks) {
        onProgress(completed, tasks.length, task.label);
        try {
          const asset = await readCompanionAsset(task.path, task.kind);
          if (task.validate) task.validate(asset);
        } catch (error) {
          await discardCompanionAsset(task.path);
          throw error;
        }
        completed++;
        onProgress(completed, tasks.length, task.label);
      }
      return completed;
    }

    async function loadBitmapFont(fontName) {
      if (!sdActiveFontVariant || !sdActiveFontSet)
        throw new Error('Bitmap font set is unavailable.');
      const definition = sdActiveFontSet.fonts.find(font => font.name === fontName);
      if (!definition) throw new Error(`Bitmap font ${fontName} is not in the active font set.`);
      const fontRoot = `companion/fonts/${sdActiveFontVariant.directory}`;
      const metricsPath = `${fontRoot}/${definition.metadata}`;
      const atlasPath = `${fontRoot}/${definition.atlas}`;
      const metrics = sdAssetCache.get(metricsPath)?.value;
      const atlasBlob = sdAssetCache.get(atlasPath)?.blob;
      const generation = sdAssetLoadGeneration;
      if (!metrics || !atlasBlob || metrics.format !== 'dipstick-companion-bitmap-font-v1' ||
          metrics.name !== fontName || metrics.atlas !== definition.atlas ||
          !Array.isArray(metrics.glyphs) || !Number.isFinite(metrics.bitmapScale) || metrics.bitmapScale <= 0 ||
          !Number.isFinite(metrics.lineHeight) || metrics.lineHeight <= 0 ||
          metrics.glyphs.some(glyph => !glyph || !Number.isFinite(glyph.advance) || glyph.advance < 0 ||
            !Number.isFinite(glyph.xOffset) || !Number.isFinite(glyph.yOffset) ||
            !Number.isFinite(glyph.width) || glyph.width < 0 ||
            !Number.isFinite(glyph.height) || glyph.height < 0))
        throw new Error(`Bitmap metrics for ${fontName} are invalid or missing.`);
      let font = sdBitmapFontImages.get(fontName);
      if (!font) {
        const objectUrl = URL.createObjectURL(atlasBlob);
        const image = new Image();
        try {
          await new Promise((resolve, reject) => {
            image.onload = resolve;
            image.onerror = () => reject(new Error(`Could not decode ${definition.atlas}.`));
            image.src = objectUrl;
          });
          if (generation !== sdAssetLoadGeneration)
            throw new Error('Bitmap atlas belongs to an expired WebGUI session.');
          for (const glyph of metrics.glyphs) {
            const bounds = glyph.atlas;
            if (bounds && (!Number.isInteger(bounds.x) || !Number.isInteger(bounds.y) ||
                !Number.isInteger(bounds.width) || !Number.isInteger(bounds.height) ||
                bounds.x < 0 || bounds.y < 0 || bounds.width < 0 || bounds.height < 0 ||
                bounds.x + bounds.width > image.naturalWidth ||
                bounds.y + bounds.height > image.naturalHeight))
              throw new Error(`${definition.atlas} has glyph bounds outside its bitmap.`);
          }
          font = {image, objectUrl};
          sdBitmapFontImages.set(fontName, font);
        } catch (error) {
          URL.revokeObjectURL(objectUrl);
          throw error;
        }
      }
      return {metrics, ...font};
    }

    async function applySelectedSdTheme(name) {
      if (!authToken || !sdThemeIndex) return;
      const theme = findSdTheme(name);
      if (!theme) {
        applyEmbeddedThemeFallback(name, 'Selected SD theme is unavailable; using the embedded fallback skin.');
        return;
      }
      const loader = byId('assetLoader');
      const generation = sdAssetLoadGeneration;
      byId('themeSelect').disabled = true;
      loader.dataset.mode = 'loading';
      loader.classList.remove('hidden');
      setAssetCacheRefreshVisible(true);
      byId('assetRetry').classList.add('hidden');
      updateAssetLoadProgress(0, themeAssetTasks(theme).length, `Loading ${theme.name} theme`);
      try {
        await ensureThemeAssets(theme, (completed, total, message) =>
          updateAssetLoadProgress(completed, total, message));
        if (!authToken || generation !== sdAssetLoadGeneration) return;
        await applySdTheme(theme);
        if (sdAssetsReady) {
          setAssetCacheRefreshVisible(false);
          loader.dataset.mode = 'ready';
          byId('assetLoadStatus').textContent = `${theme.name} theme ready (${themeAssetTasks(theme).length} resources).`;
          window.setTimeout(() => {
            if (generation === sdAssetLoadGeneration && loader.dataset.mode === 'ready')
              loader.classList.add('hidden');
          }, 1200);
        } else {
          setAssetCacheRefreshVisible(true);
          loader.dataset.mode = 'fallback';
          byId('assetLoadStatus').textContent =
            `${theme.name} theme loaded; unavailable fonts or font roles still use the embedded fallback. Retry SD resource loading when available.`;
          byId('assetRetry').classList.remove('hidden');
        }
      } catch (error) {
        if (!authToken || generation !== sdAssetLoadGeneration) return;
        setAssetCacheRefreshVisible(true);
        applyEmbeddedThemeFallback(name, `SD theme unavailable; using the embedded fallback skin. ${error.message}`);
        loader.dataset.mode = 'fallback';
        loader.classList.remove('hidden');
        byId('assetLoadStatus').textContent =
          `Could not load ${theme.name}; the embedded fallback skin remains active. ${error.message}`;
        byId('assetRetry').classList.remove('hidden');
      } finally {
        if (generation === sdAssetLoadGeneration) byId('themeSelect').disabled = false;
      }
    }

    async function loadCompanionAssets() {
      if (!authToken || sdAssetsReady) return;
      if (sdAssetLoadPromise) return sdAssetLoadPromise;
      const generation = ++sdAssetLoadGeneration;
      const isCurrent = () => generation === sdAssetLoadGeneration && Boolean(authToken);
      const loader = byId('assetLoader');
      loader.dataset.mode = 'loading';
      loader.classList.remove('hidden');
      setAssetCacheRefreshVisible(true);
      byId('assetRetry').classList.add('hidden');
      byId('themeSelect').disabled = true;
      sdActiveFontSet = null;
      sdActiveTheme = null;
      sdActiveThemeTokens = null;
      updateAssetLoadProgress(0, 2, 'Reading theme and font indexes');

      sdAssetLoadPromise = (async () => {
        let completed = 0;
        let total = 2;
        const failures = [];
        try {
          const themeIndexPath = 'companion/theme/dipstick/index.json';
          const themeIndex = await readCompanionAsset(themeIndexPath, 'json');
          try { validateThemeIndex(themeIndex); }
          catch (error) {
            await discardCompanionAsset(themeIndexPath);
            throw error;
          }
          sdThemeIndex = themeIndex;
          setThemeOptions(themeIndex);
          completed++;
          updateAssetLoadProgress(completed, total, 'Theme index loaded');

          const fontIndexPath = 'companion/fonts/fonts.json';
          const fontIndex = await readCompanionAsset(fontIndexPath, 'json');
          try { validateFontIndex(fontIndex); }
          catch (error) {
            await discardCompanionAsset(fontIndexPath);
            throw error;
          }
          sdFontIndex = fontIndex;
          completed++;
          updateAssetLoadProgress(completed, total, 'Font index loaded');

          const selectedName = byId('themeSelect').value || themes[0].name;
          const selectedTheme = findSdTheme(selectedName);
          if (!selectedTheme) throw new Error(`Selected theme ${selectedName} is not in the SD index.`);
          const preferredScale = window.devicePixelRatio >= 1.25 ? 1.5 : 1;
          const selectedFonts = fontIndex.variants.find(variant => variant.displayScale === preferredScale) ||
                                fontIndex.variants[0];
          sdActiveFontVariant = selectedFonts;
          const tasks = themeAssetTasks(selectedTheme);
          const fontSetPath = `companion/fonts/${selectedFonts.directory}/fonts.json`;
          total++;
          updateAssetLoadProgress(completed, total, `Loading ${selectedFonts.directory} font set`);
          const fontSetTask = {path: fontSetPath, kind: 'json', label: `${selectedFonts.directory} font set`,
            validate: data => {
              const names = new Set();
              const files = new Set();
              if (data.format !== 'dipstick-companion-font-set-v1' ||
                  data.displayScale !== selectedFonts.displayScale || !Array.isArray(data.fonts) ||
                  data.fonts.length !== selectedFonts.fontCount ||
                  data.fonts.some(font => {
                    if (!font || !isSafeAssetName(font.name) || !isSafeAssetName(font.metadata) ||
                        !isSafeAssetName(font.atlas) || names.has(font.name) ||
                        files.has(font.metadata) || files.has(font.atlas)) return true;
                    names.add(font.name);
                    files.add(font.metadata);
                    files.add(font.atlas);
                    return false;
                  }))
                throw new Error('Unsupported or incomplete bitmap font set.');
            }};
          const fontSet = await readCompanionAsset(fontSetPath, 'json').catch(error => {
            failures.push(`${selectedFonts.directory} font set: ${error.message}`);
            return null;
          });
          completed++;
          updateAssetLoadProgress(completed, total, `${selectedFonts.directory} font set read`);
          let fontSetValid = false;
          if (fontSet) {
            try {
              fontSetTask.validate(fontSet);
              fontSetValid = true;
              sdActiveFontSet = fontSet;
            }
            catch (error) {
              await discardCompanionAsset(fontSetPath);
              failures.push(`${fontSetTask.label}: ${error.message}`);
            }
            if (fontSetValid) {
              for (const font of fontSet.fonts) {
                if (!font || !isSafeAssetName(font.name) ||
                    !isSafeAssetName(font.metadata) || !isSafeAssetName(font.atlas)) {
                  failures.push('Bitmap font set contains an invalid font entry.');
                  continue;
                }
                const fontRoot = `companion/fonts/${selectedFonts.directory}`;
                tasks.push({path: `${fontRoot}/${font.metadata}`, kind: 'json', label: `${font.name} metrics`,
                  validate: data => {
                    if (data.format !== 'dipstick-companion-bitmap-font-v1' ||
                        data.name !== font.name || data.atlas !== font.atlas ||
                        data.bitmapScale !== selectedFonts.displayScale ||
                        !Number.isFinite(data.lineHeight) || data.lineHeight <= 0 ||
                        !Array.isArray(data.glyphs) || !data.glyphs.length)
                      throw new Error('Unsupported font metrics version or atlas reference.');
                  }});
                tasks.push({path: `${fontRoot}/${font.atlas}`, kind: 'png', label: `${font.name} PNG atlas`});
              }
            }
          }

          total += tasks.length;
          updateAssetLoadProgress(completed, total, 'Loading the selected global theme and bitmap font roles');
          for (const task of tasks) {
            if (!isCurrent()) return false;
            try {
              const asset = await readCompanionAsset(task.path, task.kind);
              if (task.validate) task.validate(asset);
            } catch (error) {
              await discardCompanionAsset(task.path);
              failures.push(`${task.label}: ${error.message}`);
            }
            completed++;
            updateAssetLoadProgress(completed, total, task.label);
          }

          if (!isCurrent()) return false;
          if (fontSetValid) {
            total += sdActiveFontSet.fonts.length;
            updateAssetLoadProgress(completed, total, 'Decoding bitmap atlases');
            for (const font of sdActiveFontSet.fonts) {
              try {
                await loadBitmapFont(font.name);
              } catch (error) {
                const fontRoot = `companion/fonts/${selectedFonts.directory}`;
                await discardCompanionAsset(`${fontRoot}/${font.metadata}`);
                await discardCompanionAsset(`${fontRoot}/${font.atlas}`);
                failures.push(`${font.name} PNG atlas: ${error.message}`);
              }
              completed++;
              updateAssetLoadProgress(completed, total, `${font.name} bitmap atlas decoded`);
            }
          }
          if (failures.length) {
            setAssetCacheRefreshVisible(true);
            applyEmbeddedThemeFallback(selectedName,
              'Some SD resources are missing or invalid; the embedded fallback skin remains active.');
            loader.dataset.mode = 'fallback';
            byId('assetLoadStatus').textContent =
              `Some SD resources are missing or invalid; the embedded fallback skin remains active. ${failures[0]}`;
            byId('assetRetry').classList.remove('hidden');
            return false;
          }
          await applySdTheme(selectedTheme);
          if (!isCurrent()) return false;
          sdAssetsReady = true;
          setAssetCacheRefreshVisible(false);
          loader.dataset.mode = 'ready';
          byId('assetLoadStatus').textContent =
            `Theme and typography resources ready: ${selectedTheme.name} theme and ${selectedFonts.directory} bitmap fonts (${completed}/${total}).`;
          window.setTimeout(() => {
            if (generation === sdAssetLoadGeneration && loader.dataset.mode === 'ready')
              loader.classList.add('hidden');
          }, 1600);
          return true;
        } catch (error) {
          if (!isCurrent()) return false;
          setAssetCacheRefreshVisible(true);
          applyEmbeddedThemeFallback(byId('themeSelect').value,
            'SD resource indexes are unavailable or invalid; the embedded fallback skin remains active.');
          loader.dataset.mode = 'fallback';
          byId('assetLoadStatus').textContent =
            `SD resources are unavailable or unsupported; the embedded fallback skin remains active. ${error.message}`;
          byId('assetRetry').classList.remove('hidden');
          return false;
        } finally {
          if (generation === sdAssetLoadGeneration) {
            sdAssetLoadPromise = null;
            byId('themeSelect').disabled = false;
          }
        }
      })();
      return sdAssetLoadPromise;
    }
