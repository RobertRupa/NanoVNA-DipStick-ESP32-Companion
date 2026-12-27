async function fetchWithTimeout(path, options = {}, timeoutMs = DEFAULT_API_TIMEOUT_MS) {
      const controller = new AbortController();
      const timer = setTimeout(() => controller.abort(), timeoutMs);
      try {
        return await fetch(path, {...options, signal: controller.signal});
      } catch (error) {
        if (error && error.name === 'AbortError')
          throw new Error(`Request timed out after ${Math.ceil(timeoutMs / 1000)} seconds.`);
        throw error;
      } finally {
        clearTimeout(timer);
      }
    }

    function encodeAppPath(path) {
      return path.split('/').map(segment => encodeURIComponent(segment)).join('/');
    }

    function appResourceUrl(app, path) {
      return `/api/v1/app-resources/${encodeURIComponent(app.id)}/${encodeAppPath(path)}`;
    }

    function releaseAppThumbnailUrls() {
      while (sdAppThumbnailUrls.length)
        URL.revokeObjectURL(sdAppThumbnailUrls.pop());
    }

    function updateSdAppShortcuts() {
      const wikiApp = sdApplications.find(app => app.id === 'wiki');
      const dipdeskApp = sdApplications.find(app => app.id === 'dipdesk');
      const wikiShortcut = byId('wikiShortcut');
      wikiShortcut.textContent = wikiApp ? wikiApp.name : 'Wiki';
      wikiShortcut.title = wikiApp ? 'Open Wiki from the SD card' : 'Open the embedded firmware wiki';
      byId('dipdeskShortcut').classList.toggle('hidden', !authToken || !dipdeskApp);
      byId('dipdeskShortcut').title = 'Open DipDesk from the SD card';
      byId('wikiEmbeddedFallback').classList.remove('hidden');
    }

    async function loadAppThumbnail(image, url, generation, token) {
      const headers = token ? {'Authorization': `Bearer ${token}`} : {};
      const response = await fetchWithTimeout(url, {headers}, SD_FILE_TIMEOUT_MS);
      if (!response.ok) throw new Error(`Thumbnail request failed (${response.status})`);
      const blob = await response.blob();
      if (!blob.size || blob.size > SD_ASSET_MAX_BYTES)
        throw new Error('Application thumbnail is empty or too large.');
      const objectUrl = URL.createObjectURL(blob);
      if (generation !== sdAppCatalogGeneration || token !== authToken) {
        URL.revokeObjectURL(objectUrl);
        return;
      }
      sdAppThumbnailUrls.push(objectUrl);
      image.src = objectUrl;
    }

    function renderSdAppCatalog(apps, generation, token) {
      releaseAppThumbnailUrls();
      const cards = byId('sdAppCards');
      cards.replaceChildren();
      for (const app of apps) {
        const card = document.createElement('article');
        card.className = 'card app-card';
        const image = document.createElement('img');
        image.className = 'app-thumbnail';
        image.alt = `${app.name} thumbnail`;
        image.loading = 'lazy';
        image.addEventListener('error', () => image.classList.add('hidden'), {once: true});
        const heading = document.createElement('h3');
        heading.textContent = app.name;
        const meta = document.createElement('p');
        meta.className = 'muted';
        meta.textContent = `Version ${app.version}${app.requiresLogin ? ' · Login required' : ' · Public'}`;
        const description = document.createElement('p');
        description.textContent = app.description;
        const actions = document.createElement('div');
        actions.className = 'actions';
        const launch = document.createElement('button');
        launch.type = 'button';
        launch.className = 'action-button';
        launch.textContent = 'Open application';
        launch.addEventListener('click', () => withBusy(() => openSdApp(app), 'apps'));
        const launchNewTab = document.createElement('button');
        launchNewTab.type = 'button';
        launchNewTab.className = 'action-button';
        launchNewTab.textContent = 'Open in new tab';
        launchNewTab.addEventListener('click', () => {
          if (!openSdAppInNewTab(app.id))
            notice('The browser blocked the new tab. Allow pop-ups for this WebGUI and try again.', 'error');
        });
        actions.append(launch, launchNewTab);
        if (app.gitUrl) {
          const gitLink = document.createElement('a');
          gitLink.className = 'wiki-link';
          gitLink.href = app.gitUrl;
          gitLink.target = '_blank';
          gitLink.rel = 'noopener noreferrer';
          gitLink.textContent = 'Source';
          actions.append(gitLink);
        }
        card.append(image, heading, meta, description, actions);
        cards.append(card);
        loadAppThumbnail(image, appResourceUrl(app, app.thumbnail), generation, token)
          .catch(() => image.classList.add('hidden'));
      }
      if (apps.length === 0) {
        const empty = document.createElement('p');
        empty.className = 'muted';
        empty.textContent = 'No compatible SD card applications were found.';
        cards.append(empty);
      }
    }

    async function loadSdAppCatalog() {
      const generation = ++sdAppCatalogGeneration;
      const token = authToken;
      byId('sdAppCatalogStatus').textContent = 'Loading applications from the NanoVNA-H4 SD card…';
      const headers = token ? {'Authorization': `Bearer ${token}`} : {};
      const response = await fetchWithTimeout('/api/v1/apps', {headers}, SD_FILE_TIMEOUT_MS);
      if (response.status === 401 && token) {
        authToken = '';
        sessionStorage.removeItem('dipstick-token');
        setAuthenticatedContent(false);
        throw new Error('Login expired. Sign in again to view protected applications.');
      }
      if (!response.ok) {
        const payload = await response.json().catch(() => ({}));
        throw new Error(payload.error || `Application catalog request failed (${response.status})`);
      }
      const payload = await response.json();
      if (generation !== sdAppCatalogGeneration || token !== authToken) return;
      const safeApps = Array.isArray(payload.apps) ? payload.apps.filter(app =>
        app && typeof app.id === 'string' && app.id.length > 0 && !/[\\/]/.test(app.id) &&
        app.id !== '.' && app.id !== '..' && typeof app.name === 'string' &&
        typeof app.version === 'string' && typeof app.description === 'string' &&
        typeof app.entry === 'string' && typeof app.thumbnail === 'string' &&
        typeof app.requiresLogin === 'boolean' &&
        (!app.requiresLogin || Boolean(token)) &&
        ![app.entry, app.thumbnail].some(path => !path || path.startsWith('/') ||
          path.split('/').some(segment => !segment || segment === '.' || segment === '..' || segment.includes('\\')))
      ) : [];
      sdApplications = safeApps;
      updateSdAppShortcuts();
      renderSdAppCatalog(sdApplications, generation, token);
      byId('sdAppCatalogStatus').textContent = `${safeApps.length} SD application(s) available.`;
      if (requestedSdAppId) {
        const requestedApp = safeApps.find(app => app.id === requestedSdAppId);
        if (requestedApp) {
          requestedSdAppId = '';
          clearSdAppLaunchRequest();
          window.setTimeout(() => withBusy(() => openSdApp(requestedApp), 'apps'), 0);
        } else if (authToken) {
          const missingAppId = requestedSdAppId;
          requestedSdAppId = '';
          clearSdAppLaunchRequest();
          byId('sdAppCatalogStatus').textContent =
            `Requested SD application "${missingAppId}" is not available.`;
        } else {
          byId('sdAppCatalogStatus').textContent =
            'Sign in to open the requested application in this tab.';
        }
      }
    }

    async function closeSdApp() {
      activeSdAppId = '';
      sdAppBridgeConsents.clear();
      await sdAppWindowControls.exit();
      const frame = byId('sdAppFrame');
      if (frame) frame.src = 'about:blank';
      byId('sdAppRuntime').classList.add('hidden');
      byId('sdAppCatalog').classList.remove('hidden');
    }

    async function openSdApp(app) {
      if (!app || (app.requiresLogin && !authToken))
        throw new Error('Sign in before opening this application.');
      const token = authToken;
      await closeSdApp();
      let resourcePrefix = `/api/v1/app-resources/${encodeURIComponent(app.id)}/`;
      if (app.requiresLogin) {
        const grant = await api('/api/v1/apps/access', 'POST', {appId: app.id});
        if (authToken !== token) return;
        if (typeof grant.capability !== 'string' || !/^[0-9a-f]{32}$/.test(grant.capability))
          throw new Error('The device returned an invalid application capability.');
        resourcePrefix = `/api/v1/app-access/${grant.capability}/${encodeURIComponent(app.id)}/`;
      }
      activeSdAppId = app.id;
      byId('sdAppRuntimeTitle').textContent = app.name;
      byId('sdAppRuntimeStatus').textContent = `Version ${app.version} · isolated sandbox`;
      const fallback = byId('sdAppEmbeddedFallback');
      const fallbackPages = {wiki: ['/wiki', 'Wiki']};
      const fallbackPage = fallbackPages[app.id];
      fallback.classList.toggle('hidden', !fallbackPage);
      if (fallbackPage) {
        fallback.href = fallbackPage[0];
        fallback.textContent = `Open embedded ${fallbackPage[1]} fallback`;
      }
      byId('sdAppCatalog').classList.add('hidden');
      byId('sdAppRuntime').classList.remove('hidden');
      byId('sdAppFrame').src = `${resourcePrefix}${encodeAppPath(app.entry)}`;
    }

    async function api(path, method = 'GET', body, timeoutMs = DEFAULT_API_TIMEOUT_MS) {
      if (!authToken) throw new Error('Log in before using DipStick controls.');
      const headers = {'Authorization': `Bearer ${authToken}`};
      const options = {method, headers};
      if (body !== undefined) {
        headers['Content-Type'] = 'application/json';
        options.body = JSON.stringify(body);
      }
      const response = await fetchWithTimeout(path, options, timeoutMs);
      const text = await response.text();
      let payload;
      try { payload = JSON.parse(text); }
      catch (_) { payload = {error: text}; }
      if (!response.ok) {
        if (response.status === 401) {
          authToken = '';
          sessionStorage.removeItem('dipstick-token');
          setAuthenticatedContent(false);
        }
        const message = payload && payload.error ? payload.error : `Request failed (${response.status})`;
        throw new Error(message);
      }
      return payload;
    }

    function appBridgeHasOnlyKeys(value, allowedKeys) {
      return value && typeof value === 'object' && !Array.isArray(value) &&
        Object.keys(value).every(key => allowedKeys.includes(key));
    }

    function appBridgePost(source, message) {
      const frame = byId('sdAppFrame');
      if (activeSdAppId && source === frame.contentWindow)
        source.postMessage(message, '*');
    }

    function confirmAppBridgeOperation(operation, args) {
      const description = {
        'h4.scan': 'run a NanoVNA-H4 sweep',
        'h4.tune': 'take repeated live-tune readings',
        'measurement.filter': 'measure filter S21',
        'measurement.chart': 'measure S21 loss',
        'measurement.choke': 'measure choke blocking',
        'measurement.cable': 'measure cable loss and delay',
        'measurement.coax': 'measure coax',
        'results.save': 'save the latest sweep on the NanoVNA-H4',
        'results.delete': 'delete a saved result',
        'calibration.action': 'perform a calibration step'
      }[operation];
      if (!description) return;
      const detail = operation === 'measurement.coax' ? ` with the far end ${args.action.toUpperCase()}` :
        operation === 'results.delete' ? ` ${args.sequence}` :
        operation === 'calibration.action' ? ` (${args.action})` : '';
      const askEveryTime = ['measurement.coax', 'results.save', 'results.delete', 'calibration.action'].includes(operation);
      const consentKey = `${activeSdAppId}:${operation}`;
      if (!askEveryTime && sdAppBridgeConsents.has(consentKey)) return;
      const appName = sdApplications.find(app => app.id === activeSdAppId)?.name || activeSdAppId;
      const repetition = askEveryTime ? '' : ' This permission remains active until the app is closed.';
      if (!window.confirm(`${appName} requests permission to ${description}${detail}.${repetition}`))
        throw new Error('The host declined this operation.');
      if (!askEveryTime) sdAppBridgeConsents.add(consentKey);
    }

    async function runAppBridgeOperation(operation, payload) {
      const args = payload === undefined ? {} : payload;
      if (!args || typeof args !== 'object' || Array.isArray(args))
        throw new Error('Invalid operation payload.');
      if (operation === 'device.status' || operation === 'device.capabilities') {
        if (Object.keys(args).length !== 0) throw new Error('This operation takes no arguments.');
        return api(operation === 'device.status' ? '/api/v1/status' : '/api/v1/capabilities');
      }
      if (operation === 'h4.tune') {
        if (!appBridgeHasOnlyKeys(args, ['frequency_hz']) ||
            !Number.isSafeInteger(args.frequency_hz) ||
            args.frequency_hz < 50000 || args.frequency_hz > 3000000000)
          throw new Error('Tune requires a valid frequency_hz value.');
        confirmAppBridgeOperation(operation, args);
        return api('/api/v1/tune', 'POST', {frequency_hz: args.frequency_hz});
      }
      if (operation === 'h4.scan') {
        const allowed = ['band_id', 'region_id', 'mode_id', 'points', 'start_hz', 'stop_hz'];
        if (!appBridgeHasOnlyKeys(args, allowed) ||
            !Number.isInteger(args.band_id) || args.band_id < 0 || args.band_id >= 32 ||
            !Number.isInteger(args.region_id) || args.region_id < 1 || args.region_id > 3 ||
            !Number.isInteger(args.mode_id) || args.mode_id < 0 || args.mode_id >= 8 ||
            !Number.isInteger(args.points) || args.points < 2 || args.points > 201)
          throw new Error('Scan requires valid band_id, region_id, mode_id, and points values.');
        const hasStart = Object.prototype.hasOwnProperty.call(args, 'start_hz');
        const hasStop = Object.prototype.hasOwnProperty.call(args, 'stop_hz');
        if (hasStart !== hasStop || (hasStart &&
            (!Number.isSafeInteger(args.start_hz) || !Number.isSafeInteger(args.stop_hz) ||
             args.start_hz < 50000 || args.start_hz >= args.stop_hz ||
             args.stop_hz > 3000000000)))
          throw new Error('Scan frequency limits must be a valid start_hz/stop_hz pair.');
        const request = {
          band_id: args.band_id,
          region_id: args.region_id,
          mode_id: args.mode_id,
          points: args.points
        };
        if (hasStart) {
          request.start_hz = args.start_hz;
          request.stop_hz = args.stop_hz;
        }
        confirmAppBridgeOperation(operation, args);
        return api('/api/v1/scan', 'POST', request, H4_REQUEST_TIMEOUT_MS);
      }
      if (operation === 'measurement.filter' || operation === 'measurement.chart') {
        if (!appBridgeHasOnlyKeys(args, ['start_hz', 'stop_hz', 'points', 'kind']) ||
            !Number.isSafeInteger(args.start_hz) || !Number.isSafeInteger(args.stop_hz) ||
            args.start_hz < 50000 || args.start_hz >= args.stop_hz || args.stop_hz > 3000000000 ||
            !Number.isInteger(args.points) || args.points < 2 || args.points > 201 ||
            (operation === 'measurement.chart' && args.kind !== 'loss') ||
            (operation === 'measurement.filter' && Object.hasOwn(args, 'kind')))
          throw new Error('Measurement requires a valid frequency range and 2–201 points.');
        confirmAppBridgeOperation(operation, args);
        if (operation === 'measurement.filter')
          return api('/api/v1/filter', 'POST', {
            start_hz: args.start_hz, stop_hz: args.stop_hz, points: args.points
          }, H4_REQUEST_TIMEOUT_MS);
        return api('/api/v1/chart', 'POST', {
          start_hz: args.start_hz, stop_hz: args.stop_hz, points: args.points, kind: 'loss'
        }, H4_REQUEST_TIMEOUT_MS);
      }
      if (operation === 'measurement.choke' || operation === 'measurement.cable') {
        if (Object.keys(args).length !== 0)
          throw new Error('This measurement operation takes no arguments.');
        confirmAppBridgeOperation(operation, args);
        return api(operation === 'measurement.choke' ? '/api/v1/choke' : '/api/v1/cable',
                   'POST', operation === 'measurement.choke' ? undefined : {}, H4_REQUEST_TIMEOUT_MS);
      }
      if (operation === 'measurement.coax') {
        if (!appBridgeHasOnlyKeys(args, ['action']) || !['open', 'short'].includes(args.action))
          throw new Error('Coax measurement action must be open or short.');
        confirmAppBridgeOperation(operation, args);
        return api('/api/v1/coax', 'POST', {action: args.action}, H4_REQUEST_TIMEOUT_MS);
      }
      if (operation === 'results.list') {
        if (Object.keys(args).length !== 0) throw new Error('Listing saved results takes no arguments.');
        return api('/api/v1/results');
      }
      if (operation === 'results.get') {
        if (!appBridgeHasOnlyKeys(args, ['sequence']) ||
            !Number.isInteger(args.sequence) || args.sequence < 1 || args.sequence > 65535)
          throw new Error('Saved result sequence must be from 1 to 65535.');
        return api(`/api/v1/results?seq=${args.sequence}`);
      }
      if (operation === 'results.compare') {
        if (!appBridgeHasOnlyKeys(args, ['sequence', 'with_sequence']) ||
            !Number.isInteger(args.sequence) || args.sequence < 1 || args.sequence > 65535 ||
            !Number.isInteger(args.with_sequence) || args.with_sequence < 1 ||
            args.with_sequence > 65535 || args.sequence === args.with_sequence)
          throw new Error('Compare requires two distinct saved result sequences from 1 to 65535.');
        return api(`/api/v1/results?compare=${args.sequence}&with=${args.with_sequence}`);
      }
      if (operation === 'results.save') {
        if (!appBridgeHasOnlyKeys(args, ['action', 'confirm']) || args.action !== 'save' || args.confirm !== true)
          throw new Error('Saving requires the explicit save action.');
        confirmAppBridgeOperation(operation, args);
        return api('/api/v1/results', 'POST', {action: 'save', confirm: true});
      }
      if (operation === 'results.delete') {
        if (!appBridgeHasOnlyKeys(args, ['sequence']) ||
            !Number.isInteger(args.sequence) || args.sequence < 1 || args.sequence > 65535)
          throw new Error('Saved result sequence must be from 1 to 65535.');
        confirmAppBridgeOperation(operation, args);
        return api(`/api/v1/results?seq=${args.sequence}&confirm=true`, 'DELETE');
      }
      if (operation === 'calibration.status') {
        if (Object.keys(args).length !== 0) throw new Error('Calibration status takes no arguments.');
        return api('/api/v1/calibration');
      }
      if (operation === 'calibration.action') {
        const actions = ['begin', 'open', 'short', 'load', 'abort'];
        const keys = args.action === 'begin' ? ['action', 'confirm', 'range'] : ['action', 'confirm'];
        if (!appBridgeHasOnlyKeys(args, keys) || !actions.includes(args.action) || args.confirm !== true ||
            (args.action === 'begin' && (!Number.isInteger(args.range) || args.range < 0 || args.range > 3)))
          throw new Error('Calibration requires a valid action and explicit confirmation.');
        confirmAppBridgeOperation(operation, args);
        const request = {action: args.action, confirm: true};
        if (args.action === 'begin') request.range = args.range;
        return api('/api/v1/calibration', 'POST', request, H4_REQUEST_TIMEOUT_MS);
      }
      throw new Error('Unsupported host operation.');
    }

    window.addEventListener('message', async event => {
      const frame = byId('sdAppFrame');
      if (activeSdAppId !== 'dipdesk' || event.source !== frame.contentWindow || event.origin !== 'null') return;
      const message = event.data;
      const validId = message && typeof message.id === 'string' &&
        /^[A-Za-z0-9._-]{1,64}$/.test(message.id);
      if (!message || typeof message !== 'object' || Array.isArray(message) || !validId)
        return;
      const reply = (ok, result) => appBridgePost(event.source, {
        channel: 'dipstick-app-v1',
        type: 'response',
        id: message.id,
        ok,
        ...(ok ? {result} : {error: result})
      });
      if (message.channel !== 'dipstick-app-v1' || message.type !== 'request' ||
          typeof message.operation !== 'string' ||
          !appBridgeHasOnlyKeys(message, ['channel', 'type', 'id', 'operation', 'payload'])) {
        reply(false, 'Invalid host bridge request.');
        return;
      }
      const activeApp = activeSdAppId;
      try {
        const result = await runAppBridgeOperation(message.operation, message.payload);
        if (activeSdAppId === activeApp) reply(true, result);
      } catch (error) {
        if (activeSdAppId === activeApp)
          reply(false, error instanceof Error ? error.message : 'Host operation failed.');
      }
    });

    function h4Api(path, method = 'GET', body, timeoutMs = H4_REQUEST_TIMEOUT_MS) {
      return api(path, method, body, timeoutMs);
    }

    async function sdRequest(path, options = {}, expectBlob = false,
                             timeoutMs = SD_FILE_TIMEOUT_MS) {
      if (!authToken) throw new Error('Log in before using SD card files.');
      const headers = {'Authorization': `Bearer ${authToken}`, ...(options.headers || {})};
      const response = await fetchWithTimeout(path, {...options, headers}, timeoutMs);
      if (response.status === 401) {
        authToken = '';
        sessionStorage.removeItem('dipstick-token');
        setAuthenticatedContent(false);
      }
      if (!response.ok) {
        const payload = await response.json().catch(() => ({}));
        const error = new Error(payload.error || `SD file request failed (${response.status})`);
        error.status = response.status;
        throw error;
      }
      return expectBlob ? response.blob() : response.json();
    }

    function sdTransferTimeout(bytes) {
      const baud = Number(byId('uartBaud').value) || 921600;
      const estimate = Math.ceil(bytes * 30000 / baud) + 60000;
      return Math.min(2140000000, Math.max(SD_FILE_TIMEOUT_MS, estimate));
    }
