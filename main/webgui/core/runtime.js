const themes = [
      // H4_THEME_DATA_START
      {name: 'DT', scheme: 'dark', colors: {bg: [0, 0, 0], panel: [26, 26, 26], text: [232, 232, 232], strong: [255, 255, 255], muted: [140, 140, 140], para: [207, 207, 207], border: [90, 90, 90], rule: [38, 38, 38], accent: [255, 208, 0], 'accent-text': [255, 208, 0], 'on-accent': [0, 0, 0], good: [46, 224, 127], warn: [255, 158, 27], trace: [255, 208, 0], 'band-fill': [23, 21, 10], 'two-line': [47, 122, 85]}},
      {name: 'NIGHT', scheme: 'dark', colors: {bg: [0, 0, 0], panel: [22, 4, 4], text: [200, 70, 58], strong: [255, 90, 74], muted: [122, 42, 34], para: [166, 58, 48], border: [74, 20, 16], rule: [34, 8, 6], accent: [200, 40, 28], 'accent-text': [255, 106, 85], 'on-accent': [0, 0, 0], good: [255, 138, 112], warn: [255, 106, 85], trace: [255, 90, 74], 'band-fill': [20, 3, 2], 'two-line': [90, 26, 20]}},
      {name: 'DAY', scheme: 'light', colors: {bg: [255, 255, 255], panel: [241, 238, 228], text: [26, 26, 26], strong: [0, 0, 0], muted: [94, 94, 94], para: [42, 42, 42], border: [138, 138, 138], rule: [214, 210, 198], accent: [20, 70, 184], 'accent-text': [20, 70, 184], 'on-accent': [255, 255, 255], good: [11, 122, 59], warn: [184, 80, 0], trace: [20, 70, 184], 'band-fill': [227, 234, 248], 'two-line': [74, 154, 108]}},
      {name: 'PHOSPHOR', scheme: 'dark', colors: {bg: [2, 10, 4], panel: [10, 31, 15], text: [108, 240, 140], strong: [184, 255, 200], muted: [47, 122, 69], para: [88, 200, 116], border: [31, 90, 48], rule: [14, 42, 22], accent: [51, 255, 102], 'accent-text': [51, 255, 102], 'on-accent': [2, 16, 6], good: [184, 255, 200], warn: [51, 255, 102], trace: [51, 255, 102], 'band-fill': [6, 24, 11], 'two-line': [31, 90, 48]}},
      {name: 'CB SAFE', scheme: 'dark', colors: {bg: [0, 0, 0], panel: [20, 26, 36], text: [232, 232, 232], strong: [255, 255, 255], muted: [140, 148, 158], para: [207, 211, 216], border: [86, 96, 108], rule: [35, 42, 51], accent: [255, 158, 27], 'accent-text': [255, 179, 71], 'on-accent': [0, 0, 0], good: [77, 163, 255], warn: [255, 158, 27], trace: [255, 158, 27], 'band-fill': [26, 20, 10], 'two-line': [44, 92, 140]}}
      // H4_THEME_DATA_END
    ];
    const themeByName = new Map(themes.map(theme => [theme.name, theme]));
    const lineChartConfigurations = new Map();
    let smithChartPoints = null;
    let advancedSmithChartPoints = null;
    let authToken = sessionStorage.getItem('dipstick-token') || '';
    let sdApplications = [];
    let sdAppCatalogGeneration = 0;
    let activeSdAppId = '';
    let requestedSdAppId = requestedSdAppIdFromLocation();
    const sdAppBridgeConsents = new Set();
    const sdAppThumbnailUrls = [];
    const sdAppWindowControls = createSdAppWindowControls(
      byId('sdAppRuntime'), byId('sdAppFullscreen'), document);
    const sdAppSidebar = createSdAppSidebar(
      byId('sdAppSidebar'), byId('sdAppSidebarToggle'), document);
    let deviceStatus = null;
    let userLedEnabled = false;
    let userLedStateAvailable = false;
    let wifiConfigured = false;
    let wifiNetworks = [];
    let capabilities = null;
    let currentScan = null;
    let calibration = null;
    let calibrationActive = false;
    let serialConsoleCursor = 0;
    let serialConsolePollTimer = null;
    let serialConsolePollInFlight = false;
    let capabilityLoadInFlight = false;
    let sdDirectory = '';
    let sdNextOffset = 0;
    let sdHasMore = false;
    let sdFilesLoaded = false;
    let sdBusy = false;
    const sdAssetCache = new Map();
    let sdAssetLoadPromise = null;
    let sdAssetLoadGeneration = 0;
    let sdAssetsReady = false;
    let sdAssetTransferQueue = Promise.resolve();
    let sdThemeIndex = null;
    let sdFontIndex = null;
    let sdActiveFontVariant = null;
    let sdActiveFontSet = null;
    let sdActiveTheme = null;
    let sdActiveThemeTokens = null;
    const sdBitmapFontImages = new Map();
    const SD_ASSET_MAX_BYTES = 8 * 1024 * 1024;
    const DEFAULT_API_TIMEOUT_MS = 15000;
    const CAPABILITY_REQUEST_TIMEOUT_MS = 3000;
    const H4_REQUEST_TIMEOUT_MS = 190000;
    const SD_FILE_TIMEOUT_MS = 190000;
    const SD_ASSET_TIMEOUT_MS = SD_FILE_TIMEOUT_MS + 180000;
    const WIFI_SCAN_TIMEOUT_MS = 30000;
    const WIFI_CONNECT_TIMEOUT_MS = 45000;
    const STM32_MAX_IMAGE_SIZE = 248 * 1024;
    const SERIAL_CONSOLE_PREVIEW_LIMIT = 12000;
    const STM32_FLASH_BASE = 0x08000000;
    const STM32_MAX_SEGMENTS = 4;
    const STM32_MAX_DFUSE_SIZE = STM32_MAX_IMAGE_SIZE + 11 + 274 +
                                 STM32_MAX_SEGMENTS * 8 + 16;
    const busyGroups = new Set();
    const busyGroupSelectors = {
      auth: '#connectForm button, #credentialForm button, #skipCredentialPrompt',
      wifi: '#wifiPanel .action-button',
      serial: '#serialSettingsForm button',
      mcp: '#mcpSettingsForm button, #mcpBearerKeyRotate',
      board: '#boardInfoRefresh',
      apps: '#sdAppCards button, #sdAppClose',
      device: '#capabilityRetry, #detectedCapabilities .action-button, #stm32Control .action-button, details .action-button'
    };
    const selectedSaved = new Set();
    const bandNames = new Map();
    const SD_THEME_OVERRIDE_PROPERTIES = [
      'bg', 'panel', 'text', 'strong', 'muted', 'para', 'border', 'rule', 'accent',
      'accent-text', 'on-accent', 'good', 'warn', 'trace-color', 'band-fill', 'two-line',
      'corner-radius', 'outline-width', 'selection-bar-width', 'page-inset-min',
      'page-inset-max', 'section-gap', 'component-gap', 'control-padding-x',
      'control-padding-y', 'soft-key-gap', 'soft-key-inset-x', 'soft-key-inset-top',
      'list-text-left', 'content-max-width', 'mobile-breakpoint', 'card-padding',
      'card-radius', 'button-min-height', 'button-radius', 'field-min-height',
      'field-radius', 'navigation-min-height', 'control-radius', 'table-row-height',
      'font-family-body', 'font-atlas-body', 'font-atlas-heading', 'font-atlas-label',
      'font-atlas-metric', 'font-atlas-compact'
    ];
    function applyTheme(name) {
      const theme = themeByName.get(name) || themes[0];
      const root = document.documentElement;
      for (const [color, rgb] of Object.entries(theme.colors)) {
        const property = color === 'trace' ? 'trace-color' : color;
        root.style.setProperty(`--${property}`, `rgb(${rgb.join(', ')})`);
      }
      root.style.colorScheme = theme.scheme;
      byId('themeSelect').value = theme.name;
      localStorage.setItem('dipstick-theme', theme.name);
      localStorage.setItem(
        'dipstick-theme-palette',
        JSON.stringify({name: theme.name, scheme: theme.scheme, colors: theme.colors})
      );
      redrawCharts();
    }
    function clearSdThemeOverrides() {
      const root = document.documentElement;
      byId('sdThemeStyle')?.remove();
      delete root.dataset.designTheme;
      delete root.dataset.navigationMode;
      for (const property of SD_THEME_OVERRIDE_PROPERTIES)
        root.style.removeProperty(`--${property}`);
    }
    applyTheme(localStorage.getItem('dipstick-theme') || themes[0].name);
    function setWebguiFontSize(value) {
      const fontSize = applyWebguiFontSize(value) || applyWebguiFontSize(18);
      byId('fontSizeSelect').value = String(fontSize);
      localStorage.setItem('dipstick-font-size', String(fontSize));
    }
    setWebguiFontSize(localStorage.getItem('dipstick-font-size') || 18);
    byId('username').value = sessionStorage.getItem('dipstick-username') || 'dipstick';
    function notice(message, kind = '') {
      const element = byId('notice');
      element.textContent = message;
      element.className = `notice ${kind}`;
    }

    function setAuthenticatedContent(visible) {
      byId('connectForm').classList.toggle('hidden', visible);
      byId('appContent').classList.toggle('hidden', !visible);
      if (!visible) {
        closeSdApp();
        sdApplications = sdApplications.filter(app => !app.requiresLogin);
        const catalogGeneration = ++sdAppCatalogGeneration;
        renderSdAppCatalog(sdApplications, catalogGeneration, '');
        byId('sdAppCatalogStatus').textContent = `${sdApplications.length} public SD application(s) available.`;
        clearCompanionAssetCache();
        sdFilesLoaded = false;
        sdDirectory = '';
        sdNextOffset = 0;
        byId('sdFilesBody').replaceChildren();
        byId('sdFilesPath').textContent = 'Directory: /';
        window.setTimeout(() => {
          if (!authToken) loadSdAppCatalog().catch(error => {
            byId('sdAppCatalogStatus').textContent = `Could not load SD applications: ${error.message}`;
          });
        }, 0);
      }
      byId('serialSessionToken').value = visible ? authToken : '';
      if (!visible) {
        byId('serialSessionToken').type = 'password';
        byId('serialSessionTokenToggle').textContent = 'Show';
        byId('mcpBearerKey').value = '';
        byId('mcpBearerKey').type = 'password';
        byId('mcpBearerKeyToggle').textContent = 'Show';
        byId('mcpBearerKeyToggle').disabled = true;
        byId('mcpBearerKeyCopy').disabled = true;
      }
      byId('deviceStatus').classList.toggle('hidden', !visible);
      byId('headerStatus').classList.toggle('hidden', !visible);
      byId('themeControl').classList.toggle('hidden', !visible);
      byId('logoutLink').classList.toggle('hidden', !visible);
      byId('wifiLoginHint').classList.toggle('hidden', visible);
      updateSdAppShortcuts();
    }

    async function withBusy(operation, group = 'device') {
      if (busyGroups.has(group)) return;
      busyGroups.add(group);
      document.querySelectorAll(busyGroupSelectors[group]).forEach(button => button.disabled = true);
      document.body.setAttribute('aria-busy', 'true');
      try {
        await operation();
      } catch (error) {
        notice(error instanceof Error ? error.message : String(error), 'error');
      } finally {
        busyGroups.delete(group);
        document.querySelectorAll(busyGroupSelectors[group]).forEach(button => button.disabled = false);
        if (busyGroups.size === 0) document.body.removeAttribute('aria-busy');
        renderCalibration();
        byId('wifiForget').disabled = !wifiConfigured || busyGroups.has('wifi');
      }
    }
