function updateSdControls() {
      byId('sdFilesParent').disabled = sdBusy || !sdDirectory;
      byId('sdFilesRefresh').disabled = sdBusy;
      byId('sdFilesMore').disabled = sdBusy;
      byId('sdFilesMore').classList.toggle('hidden', !sdHasMore);
      byId('sdFileInput').disabled = sdBusy;
      byId('sdFileUpload').disabled = sdBusy || byId('sdFileInput').files.length === 0;
      byId('sdFilesBody').querySelectorAll('button').forEach(button => {
        button.disabled = sdBusy;
      });
    }

    function confirmSdBusyAction(message) {
      const dialog = byId('sdFilesBusyDialog');
      if (dialog.open) dialog.close();
      const confirmed = window.confirm(message);
      if (confirmed && sdBusy) dialog.showModal();
      return confirmed;
    }

    async function withSdBusy(operation, message = 'Working with NanoVNA-H4 SD card…') {
      if (sdBusy) return;
      sdBusy = true;
      const dialog = byId('sdFilesBusyDialog');
      byId('sdFilesBusyMessage').textContent = message;
      try {
        dialog.showModal();
        updateSdControls();
        await operation();
      } catch (error) {
        byId('sdFilesStatus').textContent = error.message;
        notice(error.message, 'error');
      } finally {
        if (dialog.open) dialog.close();
        sdBusy = false;
        updateSdControls();
      }
    }

    function appendSdEntry(entry) {
      const row = document.createElement('tr');
      const nameCell = document.createElement('td');
      if (entry.directory) {
        const open = document.createElement('button');
        open.type = 'button';
        open.className = 'action-button';
        open.textContent = `${entry.name}/`;
        open.addEventListener('click', () => withSdBusy(() => {
          sdDirectory = sdDirectory ? `${sdDirectory}/${entry.name}` : entry.name;
          return loadSdFiles(false);
        }, 'Reading NanoVNA-H4 SD card directory…'));
        nameCell.append(open);
      } else {
        nameCell.textContent = entry.name;
      }
      const sizeCell = document.createElement('td');
      sizeCell.textContent = entry.directory ? 'Directory' : `${entry.size} bytes`;
      const actionCell = document.createElement('td');
      if (!entry.directory) {
        const download = document.createElement('button');
        download.type = 'button';
        download.className = 'action-button';
        download.textContent = 'Download';
        download.addEventListener('click', () =>
          withSdBusy(() => downloadSdFile(entry.name), 'Downloading file from NanoVNA-H4 SD card…'));
        const remove = document.createElement('button');
        remove.type = 'button';
        remove.className = 'action-button';
        remove.textContent = 'Delete';
        remove.addEventListener('click', () => withSdBusy(() => deleteSdFile(entry.name),
          'Deleting file from NanoVNA-H4 SD card…'));
        actionCell.append(download, remove);
      }
      row.append(nameCell, sizeCell, actionCell);
      byId('sdFilesBody').append(row);
    }

    async function loadSdFiles(append = false) {
      if (!append) {
        sdNextOffset = 0;
        sdHasMore = false;
        byId('sdFilesBody').replaceChildren();
      }
      const query = `path=${encodeURIComponent(sdDirectory)}&offset=${sdNextOffset}`;
      byId('sdFilesStatus').textContent = `Reading ${sdDirectory || 'SD root'}…`;
      const data = await sdRequest(`/api/v1/sd/files?${query}`);
      if (!Array.isArray(data.entries) || !Number.isInteger(data.next_offset))
        throw new Error('NanoVNA-H4 returned an invalid SD directory listing.');
      data.entries.forEach(appendSdEntry);
      sdNextOffset = data.next_offset;
      sdHasMore = data.complete !== true;
      sdFilesLoaded = true;
      byId('sdFilesPath').textContent = `Directory: /${sdDirectory}`;
      byId('sdFilesStatus').textContent = `${data.entries.length} item(s) loaded${sdHasMore ? '; more are available.' : '.'}`;
      updateSdControls();
    }

    async function downloadSdFile(name) {
      const path = sdDirectory ? `${sdDirectory}/${name}` : name;
      byId('sdFilesStatus').textContent = `Downloading ${path}…`;
      const blob = await sdRequest(`/api/v1/sd/file?path=${encodeURIComponent(path)}`, {}, true,
                                   sdTransferTimeout(8 * 1024 * 1024));
      const url = URL.createObjectURL(blob);
      const link = document.createElement('a');
      link.href = url;
      link.download = name;
      link.click();
      setTimeout(() => URL.revokeObjectURL(url), 1000);
      byId('sdFilesStatus').textContent = `Downloaded ${path} (${blob.size} bytes).`;
    }

    async function deleteSdFile(name) {
      const path = sdDirectory ? `${sdDirectory}/${name}` : name;
      if (!confirmSdBusyAction(`Permanently delete ${path} from the NanoVNA-H4 SD card?`))
        return;
      byId('sdFilesStatus').textContent = `Deleting ${path}…`;
      await sdRequest(
        `/api/v1/sd/file?path=${encodeURIComponent(path)}&confirm=true`,
        {method: 'DELETE'}
      );
      await loadSdFiles(false);
      byId('sdFilesStatus').textContent = `Deleted ${path}.`;
    }

    async function uploadSdFile() {
      const file = byId('sdFileInput').files[0];
      if (!file) throw new Error('Choose a file to upload first.');
      if (file.size > 8 * 1024 * 1024) throw new Error('SD uploads are limited to 8 MiB.');
      const path = sdDirectory ? `${sdDirectory}/${file.name}` : file.name;
      const upload = overwrite => sdRequest(
        `/api/v1/sd/file?path=${encodeURIComponent(path)}&overwrite=${overwrite}`,
        {method: 'POST', headers: {'Content-Type': 'application/octet-stream'}, body: file},
        false, sdTransferTimeout(file.size)
      );
      byId('sdFilesStatus').textContent = `Uploading ${path}…`;
      try {
        await upload(false);
      } catch (error) {
        if (error.status !== 409 ||
            !confirmSdBusyAction(`${path} already exists. Replace it on the NanoVNA-H4 SD card?`))
          throw error;
        await upload(true);
      }
      byId('sdFileInput').value = '';
      await loadSdFiles(false);
      byId('sdFilesStatus').textContent = `Uploaded ${path} (${file.size} bytes).`;
    }

    async function goToSdParent() {
      const separator = sdDirectory.lastIndexOf('/');
      sdDirectory = separator < 0 ? '' : sdDirectory.slice(0, separator);
      await loadSdFiles(false);
    }

    async function loadDeviceStatus() {
      const response = await fetchWithTimeout('/api/v1/status');
      if (!response.ok) throw new Error(`Status request failed (${response.status})`);
      const status = await response.json();
      deviceStatus = status;
      byId('c5BatteryInfoPanel').classList.toggle('hidden', status.target !== 'esp32c5');
      if (status.credentials_default === true && status.default_username) {
        if (!sessionStorage.getItem('dipstick-username')) byId('username').value = status.default_username;
        byId('changeUsername').value = status.default_username;
      }
      byId('deviceStatus').textContent = `${status.device} · ${status.target} · ${status.version}`;
    }

    function renderUserLedState(enabled) {
      userLedEnabled = enabled;
      userLedStateAvailable = true;
      byId('userLedToggle').disabled = false;
      byId('userLedToggle').setAttribute('aria-pressed', String(enabled));
      byId('userLedToggle').textContent = enabled ? 'Turn user LED off' : 'Turn user LED on';
      byId('userLedStatus').textContent = `User LED is ${enabled ? 'on' : 'off'}.`;
    }

    async function loadUserLedStatus() {
      byId('userLedToggle').disabled = true;
      userLedStateAvailable = false;
      byId('userLedStatus').textContent = 'Reading user LED state…';
      try {
        const led = await api('/api/v1/user-led');
        if (typeof led.enabled !== 'boolean') throw new Error('Invalid LED status response.');
        renderUserLedState(led.enabled);
      } catch (error) {
        byId('userLedStatus').textContent = `Could not read user LED state: ${error.message}`;
      }
    }

    async function toggleUserLed() {
      if (!userLedStateAvailable) return;
      byId('userLedToggle').disabled = true;
      byId('userLedStatus').textContent = 'Updating user LED…';
      try {
        const led = await api('/api/v1/user-led', 'POST', {enabled: !userLedEnabled});
        if (typeof led.enabled !== 'boolean') throw new Error('Invalid LED status response.');
        renderUserLedState(led.enabled);
      } catch (error) {
        userLedStateAvailable = false;
        byId('userLedStatus').textContent = `Could not update user LED: ${error.message}`;
      } finally {
        byId('userLedToggle').disabled = !userLedStateAvailable;
      }
    }

    async function loadBatteryStatus() {
      byId('batteryStatus').textContent = 'Reading battery voltage…';
      try {
        const battery = await api('/api/v1/battery');
        byId('batteryVoltage').textContent = battery.battery_present === true
          ? `${(Number(battery.battery_voltage_mv) / 1000).toFixed(2)} V`
          : 'Not detected';
        byId('batteryPresence').textContent = battery.battery_present === true
          ? 'Connected' : 'Not detected';
        byId('batteryCharging').textContent = battery.charging_status_available === true
          ? (battery.charging_status || 'Unknown') : 'Not exposed by hardware';
        byId('batteryStatus').textContent = `Updated ${new Date().toLocaleTimeString()}.`;
      } catch (error) {
        byId('batteryVoltage').textContent = 'Unavailable';
        byId('batteryPresence').textContent = 'Unavailable';
        byId('batteryStatus').textContent = `Could not read battery status: ${error.message}`;
      }
      await loadUserLedStatus();
    }

    async function loadSerialSettings() {
      const settings = await api('/api/v1/serial/settings');
      byId('uartBaud').value = String(settings.uart_baud);
      byId('uartBaudStatus').textContent = 'Choose the ESP32 UART rate that matches the NanoVNA-H4, then apply it.';
      byId('serialUsbEnabled').checked = settings.usb_enabled === true;
      byId('serialTcpEnabled').checked = settings.tcp_enabled === true;
      byId('serialTcpPort').value = String(settings.tcp_port);
      byId('serialTcpAuthRequired').checked = settings.tcp_auth_required === true;
    }

    async function loadMcpSettings() {
      const settings = await api('/api/v1/mcp/settings');
      byId('mcpEnabled').checked = settings.enabled === true;
      byId('mcpEndpoint').value = '/mcp';
      byId('mcpAllowedOrigins').value = typeof settings.allowed_origins === 'string'
        ? settings.allowed_origins : '';
      byId('mcpBearerKey').value = '';
      byId('mcpBearerKey').type = 'password';
      byId('mcpBearerKeyToggle').disabled = true;
      byId('mcpBearerKeyCopy').disabled = true;
      byId('mcpBearerKeyToggle').textContent = 'Show';
      byId('mcpKeyStatus').textContent = settings.key_configured === true
        ? 'A Bearer key is configured. Its value cannot be read; rotate it to reveal a new key.'
        : 'No Bearer key is configured. Generate one before connecting an MCP client.';
    }

    async function saveMcpSettings() {
      byId('mcpSettingsStatus').textContent = 'Saving MCP settings…';
      try {
        await api('/api/v1/mcp/settings', 'POST', {
          enabled: byId('mcpEnabled').checked,
          allowed_origins: byId('mcpAllowedOrigins').value
        });
        byId('mcpSettingsStatus').textContent = 'MCP settings saved.';
        notice('MCP settings saved.', 'good');
      } catch (error) {
        byId('mcpSettingsStatus').textContent = `Could not save MCP settings: ${error.message}`;
        throw error;
      }
    }

    async function rotateMcpKey() {
      if (!window.confirm('Generate a new MCP Bearer key? Any existing key will stop working immediately.'))
        return;
      byId('mcpKeyStatus').textContent = 'Generating a new MCP Bearer key…';
      try {
        const result = await api('/api/v1/mcp/key', 'POST');
        if (typeof result.bearer_key !== 'string' || result.bearer_key.length !== 64)
          throw new Error('Invalid MCP key response.');
        byId('mcpBearerKey').value = result.bearer_key;
        byId('mcpBearerKey').type = 'password';
        byId('mcpBearerKeyToggle').disabled = false;
        byId('mcpBearerKeyCopy').disabled = false;
        byId('mcpBearerKeyToggle').textContent = 'Show';
        byId('mcpKeyStatus').textContent = 'New key generated. Copy and save it now; it will not be available after leaving or refreshing this page.';
      } catch (error) {
        byId('mcpKeyStatus').textContent = `Could not generate MCP key: ${error.message}`;
        throw error;
      }
    }

    async function copyMcpKey() {
      const field = byId('mcpBearerKey');
      if (!field.value) return;
      const wasMasked = field.type === 'password';
      try {
        if (navigator.clipboard && window.isSecureContext) {
          await navigator.clipboard.writeText(field.value);
        } else {
          field.type = 'text';
          field.select();
          if (!document.execCommand('copy')) throw new Error('clipboard unavailable');
          field.setSelectionRange(0, 0);
          if (wasMasked) field.type = 'password';
        }
        notice('New MCP Bearer key copied to clipboard.', 'good');
      } catch (_) {
        if (wasMasked) field.type = 'password';
        notice('Could not copy the MCP key; reveal it and copy it manually.', 'error');
      }
    }

    function formatBytes(value) {
      let size = Number(value);
      if (!Number.isFinite(size) || size < 0) return 'Unavailable';
      const units = ['B', 'KiB', 'MiB', 'GiB'];
      let unit = 0;
      while (size >= 1024 && unit < units.length - 1) {
        size /= 1024;
        unit++;
      }
      return `${size.toFixed(unit === 0 ? 0 : 2)} ${units[unit]}`;
    }


    function addBoardMetric(label, value) {
      const metric = document.createElement('div');
      metric.className = 'metric';
      const caption = document.createElement('span');
      caption.textContent = label;
      const text = document.createElement('strong');
      text.textContent = value;
      metric.append(caption, text);
      byId('boardInfoMetrics').append(metric);
    }

    function addBoardProgress(container, label, value, total, text) {
      const row = document.createElement('div');
      row.className = 'board-info-progress';
      const name = document.createElement('span');
      name.textContent = label;
      const amount = document.createElement('span');
      amount.textContent = text;
      const progress = document.createElement('progress');
      progress.max = Math.max(1, Number(total) || 1);
      progress.value = Math.min(progress.max, Math.max(0, Number(value) || 0));
      progress.setAttribute('aria-label', label);
      row.append(name, amount, progress);
      container.append(row);
    }

    function renderBoardInfo(info) {
      const metrics = byId('boardInfoMetrics');
      const progress = byId('boardInfoProgress');
      const partitionList = byId('boardInfoPartitions');
      metrics.replaceChildren();
      progress.replaceChildren();
      partitionList.replaceChildren();

      addBoardMetric('Chip / ESP-IDF target', `${info.chip_model || 'Unknown'} / ${info.target || 'Unknown'}`);
      addBoardMetric('Chip revision / cores', `${info.chip_revision} / ${info.cores}`);
      addBoardMetric('Wireless hardware', info.wireless || 'Unknown');
      addBoardMetric('Features', Array.isArray(info.features) && info.features.length
        ? info.features.join(', ') : 'None reported');
      addBoardMetric('Feature bitmask', `0x${Number(info.chip_features || 0).toString(16)}`);
      addBoardMetric('Firmware', `${info.firmware_project || 'Unknown'} ${info.firmware_version || ''}`.trim());
      addBoardMetric('ESP-IDF version', info.idf_version || 'Unknown');
      addBoardMetric('Build date / time', `${info.firmware_build_date || 'Unknown'} ${info.firmware_build_time || ''}`.trim());
      const uptimeSeconds = Math.max(0, Number(info.uptime_seconds) || 0);
      addBoardMetric('Uptime', `${Math.floor(uptimeSeconds / 86400)} d ${Math.floor((uptimeSeconds % 86400) / 3600)} h ${Math.floor((uptimeSeconds % 3600) / 60)} min`);
      addBoardMetric('Reset reason', info.reset_reason || 'Unknown');
      addBoardMetric('Running / boot partition', `${info.running_partition || 'Unknown'} / ${info.boot_partition || 'Unknown'}`);
      addBoardMetric('Physical flash', formatBytes(info.flash_size));
      addBoardMetric('Secure version', String(info.firmware_secure_version ?? 'Unknown'));

      const cpuMHz = Number(info.cpu_mhz) || 0;
      const cpuMaxMHz = Number(info.cpu_max_mhz) || 0;
      addBoardProgress(progress, 'CPU clock', cpuMHz, cpuMaxMHz,
        `${cpuMHz} / ${cpuMaxMHz} MHz`);
      const internalTotal = Number(info.internal_heap_total) || 0;
      const internalFree = Number(info.internal_heap_free) || 0;
      addBoardProgress(progress, 'Internal heap used', internalTotal - internalFree,
        internalTotal, `${formatBytes(internalTotal - internalFree)} / ${formatBytes(internalTotal)} used`);
      addBoardMetric('Internal heap free / minimum free',
        `${formatBytes(internalFree)} / ${formatBytes(info.internal_heap_min_free)}`);
      addBoardMetric('Internal largest free block', formatBytes(info.internal_heap_largest_free));

      const psramTotal = Number(info.psram_total) || 0;
      const psramFree = Number(info.psram_free) || 0;
      if (psramTotal > 0) {
        addBoardProgress(progress, 'PSRAM heap used', psramTotal - psramFree, psramTotal,
          `${formatBytes(psramTotal - psramFree)} / ${formatBytes(psramTotal)} used`);
        addBoardMetric('PSRAM free / minimum free',
          `${formatBytes(psramFree)} / ${formatBytes(info.psram_min_free)}`);
        addBoardMetric('PSRAM largest free block', formatBytes(info.psram_largest_free));
      } else {
        addBoardMetric('PSRAM', 'Not detected or not enabled');
      }

      const flashSize = Number(info.flash_size) || 0;
      (Array.isArray(info.partitions) ? info.partitions : []).forEach(partition => {
        const row = document.createElement('div');
        row.className = 'board-info-partition';
        const label = partition.label || 'Unnamed partition';
        const kind = `${partition.type || 'unknown'} · subtype ${partition.subtype}`;
        const state = [partition.running ? 'running' : '', partition.boot ? 'boot' : '',
          partition.encrypted ? 'encrypted' : '', partition.readonly ? 'read-only' : '']
          .filter(Boolean).join(' · ');
        const description = `${label} (${kind})${state ? ` · ${state}` : ''}`;
        if (flashSize > 0) {
          addBoardProgress(row, description, partition.size, flashSize,
            `${formatBytes(partition.size)} · 0x${Number(partition.address).toString(16)}`);
        } else {
          const unavailable = document.createElement('span');
          unavailable.textContent = `${description} · ${formatBytes(partition.size)} · 0x${Number(partition.address).toString(16)}`;
          row.append(unavailable);
        }
        partitionList.append(row);
      });
      byId('boardInfoStatus').textContent = 'Board information refreshed.';
    }

    async function loadBoardInfo() {
      byId('boardInfoStatus').textContent = 'Reading ESP32 board information…';
      try {
        renderBoardInfo(await api('/api/v1/board-info'));
      } catch (error) {
        byId('boardInfoStatus').textContent = `Could not load board info: ${error.message}`;
        throw error;
      }
    }

    async function saveSerialSettings() {
      const portValue = byId('serialTcpPort').value.trim();
      const tcpPort = Number(portValue);
      if (!portValue || !Number.isInteger(tcpPort) || tcpPort < 1024 || tcpPort > 65535) {
        const message = 'TCP port must be a whole number from 1024 through 65535.';
        byId('serialSettingsStatus').textContent = message;
        throw new Error(message);
      }

      byId('serialSettingsStatus').textContent = 'Saving serial console settings…';
      try {
        await api('/api/v1/serial/settings', 'POST', {
          usb_enabled: byId('serialUsbEnabled').checked,
          tcp_enabled: byId('serialTcpEnabled').checked,
          tcp_port: tcpPort,
          tcp_auth_required: byId('serialTcpAuthRequired').checked
        });
        byId('serialSettingsStatus').textContent = 'Serial console settings saved.';
        notice('Serial console settings saved.', 'good');
      } catch (error) {
        byId('serialSettingsStatus').textContent = `Could not save serial settings: ${error.message}`;
        throw error;
      }
    }

    async function copySerialSessionToken() {
      if (!authToken) return;
      const field = byId('serialSessionToken');
      const wasMasked = field.type === 'password';
      try {
        if (navigator.clipboard && window.isSecureContext) {
          await navigator.clipboard.writeText(authToken);
        } else {
          field.type = 'text';
          field.select();
          if (!document.execCommand('copy')) throw new Error('clipboard unavailable');
          field.setSelectionRange(0, 0);
          if (wasMasked) field.type = 'password';
        }
        notice('Current session token copied to clipboard.', 'good');
      } catch (_) {
        if (wasMasked) field.type = 'password';
        notice('Could not copy the token; reveal it and copy it manually.', 'error');
      }
    }

    async function refreshSerialConsolePreview() {
      if (!authToken || serialConsolePollInFlight) return;
      serialConsolePollInFlight = true;
      try {
        const data = await api(
          `/api/v1/serial/console?after=${encodeURIComponent(serialConsoleCursor)}`);
        if (!Number.isSafeInteger(data.cursor) || data.cursor < 0 ||
            typeof data.data !== 'string')
          throw new Error('Invalid serial console response.');

        serialConsoleCursor = data.cursor;
        if (data.data) {
          const preview = byId('stm32ConsolePreview');
          const wasAtBottom = preview.scrollHeight - preview.scrollTop <=
                              preview.clientHeight + 24;
          preview.textContent = (preview.textContent + data.data)
            .slice(-SERIAL_CONSOLE_PREVIEW_LIMIT);
          if (wasAtBottom) preview.scrollTop = preview.scrollHeight;
          byId('stm32ConsoleStatus').textContent = 'Shared STM32 UART output updated.';
        }
      } catch (error) {
        byId('stm32ConsoleStatus').textContent = `Console preview unavailable: ${error.message}`;
      } finally {
        serialConsolePollInFlight = false;
      }
    }

    function startSerialConsolePolling() {
      if (serialConsolePollTimer !== null) return;
      refreshSerialConsolePreview();
      serialConsolePollTimer = setInterval(() => {
        if (authToken) refreshSerialConsolePreview();
      }, 1000);
    }

    function fillSelect(select, items, selectedId, placeholder) {
      select.replaceChildren();
      if (placeholder) select.add(new Option(placeholder, ''));
      for (const item of items) {
        const option = new Option(item.name, String(item.id));
        select.add(option);
        if (item.id === selectedId) option.selected = true;
      }
    }

    const capabilityPanelFeatures = ['scan', 'tune', 'calibration', 'cable', 'coax', 'results', 'config', 'chart', 'advanced'];

    function renderCapabilityPanels(source) {
      const container = byId('featurePanels');
      const section = byId('detectedCapabilities');
      const features = source && source.features;
      byId('detectedCapabilitiesTitle').textContent =
        source && typeof source.name === 'string' && source.name.trim()
          ? source.name.trim()
          : 'Detected capabilities';
      container.replaceChildren();
      lineChartConfigurations.delete('advancedChartCanvas');
      advancedSmithChartPoints = null;
      container.classList.add('hidden');
      section.classList.add('hidden');
      if (!features || typeof features !== 'object') return 0;

      let grid = null;
      let count = 0;
      for (const feature of capabilityPanelFeatures) {
        if (features[feature] !== true) continue;
        const template = byId(`capability-${feature}`);
        if (!template) continue;
        const panel = template.content.cloneNode(true);
        if (feature === 'scan') {
          container.append(panel);
        } else {
          if (!grid) {
            grid = document.createElement('div');
            grid.className = 'grid';
          }
          grid.append(panel);
        }
        count++;
      }
      if (grid) container.append(grid);
      if (count > 0) {
        container.classList.remove('hidden');
        section.classList.remove('hidden');
      }
      return count;
    }

    function renderAdvancedActions(source) {
      const target = byId('advancedActions');
      if (!target) return;
      target.replaceChildren();
      const actions = source && Array.isArray(source.advanced) ? source.advanced : [];
      for (const action of actions) {
        if (!action || typeof action.id !== 'string' || typeof action.name !== 'string') continue;
        const button = document.createElement('button');
        button.type = 'button';
        button.className = 'action-button';
        button.textContent = action.name;
        button.dataset.advancedId = action.id;
        target.append(button);
      }
      byId('advancedStatus').textContent = actions.length
        ? `${actions.length} Advanced tool(s) advertised by the NanoVNA-H4.`
        : 'No Advanced tools were listed by the NanoVNA-H4 firmware.';
    }


    function showCapabilitiesError(error) {
      renderCapabilityPanels(null);
      byId('featureStatus').textContent = error || 'Could not load NanoVNA-H4 capabilities.';
      notice('NanoVNA-H4 features are unavailable.', 'error');
    }

    async function testSerialConnection() {
      byId('serialTestStatus').textContent = 'Testing the NanoVNA-H4 serial connection…';
      try {
        const result = await h4Api('/api/v1/command', 'POST', {command: 'version'});
        if (typeof result.output !== 'string' || !result.output.trim())
          throw new Error('The NanoVNA-H4 returned no response to the version command.');
        byId('serialTestStatus').textContent = 'Serial connection test passed; the NanoVNA-H4 responded.';
        notice('NanoVNA-H4 serial connection test passed.', 'good');
      } catch (error) {
        byId('serialTestStatus').textContent = `Serial connection test failed: ${error.message}`;
        throw error;
      }
    }

    async function loadCapabilities(forceRefresh = false) {
      if (capabilityLoadInFlight) return;
      capabilityLoadInFlight = true;
      byId('capabilityRetry').disabled = true;
      capabilities = null;
      renderCapabilityPanels(null);
      byId('featureStatus').textContent = 'Loading available functions from the NanoVNA-H4…';
      const started = Date.now();
      const warnings = [];
      try {
        let result = await api(`/api/v1/capabilities${forceRefresh ? '?refresh=1' : ''}`,
                               'GET', undefined, CAPABILITY_REQUEST_TIMEOUT_MS);
        while (result.state === 'loading' && Date.now() - started < 10000) {
          await new Promise(resolve => setTimeout(resolve, 300));
          result = await api('/api/v1/capabilities', 'GET', undefined,
                             CAPABILITY_REQUEST_TIMEOUT_MS);
        }
        if (result.state !== 'ready') {
          showCapabilitiesError(result.error || 'Timed out waiting for NanoVNA-H4 capabilities.');
          return;
        }

        capabilities = result;
        const panelCount = renderCapabilityPanels(capabilities);
        renderAdvancedActions(capabilities);
        if (capabilities.features.scan === true) {
          bandNames.clear();
          for (const band of capabilities.bands) bandNames.set(band.id, band.name);
          fillSelect(byId('bandSelect'), capabilities.bands, capabilities.selected.band_id, 'Select a band');
          fillSelect(byId('multiBands'), capabilities.bands, -1, null);
          fillSelect(byId('regionSelect'), capabilities.regions, capabilities.selected.region_id, null);
          fillSelect(byId('modeSelect'), capabilities.modes, capabilities.selected.mode_id, null);
          updateBandHint();
        }
        if (capabilities.features.calibration === true) {
          const thisBand = byId('calRange').querySelector('option[value="3"]');
          thisBand.disabled = capabilities.selected.band_id < 0;
          try {
            await refreshCalibration();
          } catch (error) {
            warnings.push(`Calibration status unavailable: ${error.message}`);
          }
        }
        if (capabilities.features.results === true) {
          try {
            await refreshSavedResults();
          } catch (error) {
            warnings.push(`Saved results unavailable: ${error.message}`);
          }
        }
        if (capabilities.features.config === true) {
          try {
            await loadDipstickConfig();
          } catch (error) {
            byId('configStatus').textContent = `Could not load NanoVNA-H4 configuration: ${error.message}`;
          }
        }
        byId('featureStatus').textContent = (panelCount
          ? `Loaded ${panelCount} function panel(s) advertised by the NanoVNA-H4.`
          : 'NanoVNA-H4 responded, but did not advertise any supported WebGUI functions.') +
          (warnings.length ? ` ${warnings.join(' ')}` : '');
        notice(`NanoVNA-H4 capabilities loaded; ${panelCount} advertised feature panel(s) available.`,
               warnings.length ? 'error' : 'good');
      } catch (error) {
        showCapabilitiesError(error.message);
      } finally {
        capabilityLoadInFlight = false;
        byId('capabilityRetry').disabled = false;
      }
    }

    async function connect() {
      notice('Checking the device and Wi-Fi…');
      await loadDeviceStatus().catch(error => {
        deviceStatus = null;
        byId('deviceStatus').textContent = `Device status unavailable: ${error.message}`;
      });
      if (promptDefaultCredentials()) return;
      await refreshWifiStatus().catch(error => {
        byId('wifiStatus').textContent = `Could not load Wi-Fi status: ${error.message}`;
      });
      if (!authToken) return;
      setAuthenticatedContent(true);
      await loadSdAppCatalog().catch(error => {
        byId('sdAppCatalogStatus').textContent = `Could not load SD applications: ${error.message}`;
      });
      loadCompanionAssets();
      byId('wifiPanel').classList.remove('hidden');
      notice('Signed in. Wi-Fi setup is ready; checking NanoVNA-H4 features in the background…', 'good');
      loadSerialSettings().catch(error => {
        byId('serialSettingsStatus').textContent = `Could not load serial settings: ${error.message}`;
      });
      loadMcpSettings().catch(error => {
        byId('mcpSettingsStatus').textContent = `Could not load MCP settings: ${error.message}`;
      });
      startSerialConsolePolling();
      loadCapabilities();
    }

    function renderWifiStatus(status) {
      const state = status.state || 'unknown';
      wifiConfigured = status.configured === true;
      if (state === 'connected') {
        const hostnameLink = document.createElement('a');
        hostnameLink.href = 'http://dipstick.local/';
        hostnameLink.textContent = 'http://dipstick.local/';
        byId('wifiStatus').replaceChildren(
          document.createTextNode(`Connected to ${status.ssid || 'router'} · `),
          hostnameLink
        );
      } else if (state === 'connecting') {
        byId('wifiStatus').textContent = 'Connecting to the router…';
      } else if (state === 'disconnected') {
        byId('wifiStatus').textContent = status.configured
          ? `Router connection unavailable; recovery access point is active. Saved network: ${status.ssid || 'unknown'}.`
          : 'Router is not connected; the setup access point is active.';
      } else {
        byId('wifiStatus').textContent = status.configured
          ? `Setup access point is active. Saved network: ${status.ssid || 'unknown'}.`
          : 'Setup access point is active; no router network is saved.';
      }
      byId('wifiIpLine').classList.toggle('hidden', !status.ip);
      if (status.ip) {
        byId('wifiIpLink').href = `http://${status.ip}/`;
        byId('wifiIpLink').textContent = `http://${status.ip}/`;
      }
      byId('wifiRecovery').classList.add('hidden');
      byId('wifiForget').disabled = !wifiConfigured || busyGroups.has('wifi');
    }

    async function refreshWifiStatus() {
      renderWifiStatus(await api('/api/v1/wifi/status', 'GET', undefined,
                                 DEFAULT_API_TIMEOUT_MS));
    }

    async function scanWifiNetworks() {
      const select = byId('wifiNetworkSelect');
      wifiNetworks = [];
      select.replaceChildren(new Option('Scanning for networks…', ''));
      byId('wifiScanStatus').textContent = 'Scanning nearby Wi-Fi networks…';
      try {
        const result = await api('/api/v1/wifi/scan', 'GET', undefined,
                                 WIFI_SCAN_TIMEOUT_MS);
        wifiNetworks = Array.isArray(result.networks) ? result.networks : [];
        select.replaceChildren(new Option(
          wifiNetworks.length ? 'Choose a nearby network' : 'No networks found', ''));
        wifiNetworks.forEach((network, index) => {
          const option = new Option(
            `${network.ssid} · ${network.rssi} dBm · ${network.security}`,
            String(index));
          select.add(option);
        });
        byId('wifiScanStatus').textContent = wifiNetworks.length
          ? `Found ${wifiNetworks.length} network(s). Select one, then enter its password. Hidden networks can be entered manually.`
          : 'No visible networks found. Check the router or enter a hidden network manually.';
      } catch (error) {
        wifiNetworks = [];
        select.replaceChildren(new Option('Network scan failed', ''));
        byId('wifiScanStatus').textContent = `Scan failed: ${error.message}`;
        throw error;
      }
    }

    function selectWifiNetwork() {
      const selectedValue = byId('wifiNetworkSelect').value;
      if (selectedValue === '') return;
      const index = Number(selectedValue);
      const network = wifiNetworks[index];
      if (!Number.isInteger(index) || !network) return;
      byId('wifiSsid').value = network.ssid;
      byId('wifiRouterPassword').focus();
    }

    async function connectWifi() {
      const ssid = byId('wifiSsid').value;
      const password = byId('wifiRouterPassword').value;
      if (ssid.length === 0) throw new Error('Enter the router SSID.');
      byId('wifiRouterPassword').value = '';
      byId('wifiStatus').textContent = 'Connecting to the router… The setup access point remains available during this attempt.';
      notice('Connecting to router Wi-Fi…');
      let status;
      try {
        status = await api('/api/v1/wifi/connect', 'POST', {ssid, password},
                           WIFI_CONNECT_TIMEOUT_MS);
      } catch (error) {
        await refreshWifiStatus().catch(() => {});
        throw error;
      }
      renderWifiStatus(status);
      notice(`Connected to ${status.ssid || 'router'}; switch this device to the same Wi-Fi network.`, 'good');
    }

    async function forgetWifi() {
      if (!window.confirm('Forget the saved router network and return to the DipStick setup access point?')) return;
      await api('/api/v1/wifi/forget', 'POST', {confirm: true},
                DEFAULT_API_TIMEOUT_MS);
      byId('wifiRouterPassword').value = '';
      byId('wifiNetworkSelect').value = '';
      wifiConfigured = false;
      byId('wifiStatus').textContent = 'Router credentials removed. The setup access point will be available shortly at 192.168.4.1.';
      byId('wifiIpLine').classList.add('hidden');
      byId('wifiRecovery').classList.remove('hidden');
      byId('wifiForget').disabled = true;
      notice('Wi-Fi settings forgotten; reconnect to the setup access point at 192.168.4.1.', 'good');
    }



    function promptDefaultCredentials() {
      if (deviceStatus && deviceStatus.credentials_default === true &&
          sessionStorage.getItem('dipstick-default-prompt-dismissed') !== '1') {
        byId('credentialPrompt').showModal();
        return true;
      }
      return false;
    }

    async function login() {
      const response = await fetchWithTimeout('/api/v1/auth/login', {
        method: 'POST',
        headers: {'Content-Type': 'application/json'},
        body: JSON.stringify({username: byId('username').value, password: byId('password').value})
      });
      const payload = await response.json().catch(() => ({}));
      if (!response.ok) throw new Error(payload.error || `Login failed (${response.status})`);
      authToken = payload.token;
      sessionStorage.setItem('dipstick-token', authToken);
      sessionStorage.setItem('dipstick-username', byId('username').value);
      await connect();
      byId('password').value = '';
    }

    async function logout() {
      try {
        await api('/api/v1/auth/logout', 'POST');
      } finally {
        authToken = '';
        sessionStorage.removeItem('dipstick-token');
        setAuthenticatedContent(false);
        byId('wifiPanel').classList.add('hidden');
      }
      notice('Logged out.', 'good');
    }

    async function changeCredentials() {
      const username = byId('changeUsername').value;
      const password = byId('changePassword').value;
      const result = await api('/api/v1/auth/credentials', 'POST', {username, password},
                               60000);
      authToken = result.token;
      sessionStorage.setItem('dipstick-token', authToken);
      sessionStorage.setItem('dipstick-username', username);
      sessionStorage.setItem('dipstick-default-prompt-dismissed', '1');
      byId('username').value = username;
      byId('password').value = '';
      byId('changePassword').value = '';
      byId('credentialPrompt').close();
      await connect();
      notice('WebGUI login changed and saved. The Wi-Fi access-point password was not changed.', 'good');
    }

    function updateBandHint() {
      const selectedBand = byId('bandSelect').value;
      const id = selectedBand === '' ? -1 : Number(selectedBand);
      const band = capabilities && capabilities.bands.find(item => item.id === id);
      if (!band) {
        byId('bandHint').textContent = 'Choose a profile. Leaving both frequency limits blank uses the full band range.';
        return;
      }
      byId('scanStart').placeholder = String(band.low_hz);
      byId('scanStop').placeholder = String(band.high_hz);
      byId('scanStart').max = band.high_hz;
      byId('scanStop').max = band.high_hz;
      byId('bandHint').textContent = `${band.name}: ${(band.low_hz / 1e6).toFixed(3)}–${(band.high_hz / 1e6).toFixed(3)} MHz · calibration slot ${band.calibration_slot}`;
    }

    function metric(container, label, value) {
      const item = document.createElement('div');
      item.className = 'metric';
      const caption = document.createElement('span');
      caption.textContent = label;
      const result = document.createElement('strong');
      result.textContent = value;
      item.append(caption, result);
      container.append(item);
    }

    function formatMHz(value) {
      return Number.isFinite(value) && value > 0 ? `${(value / 1e6).toFixed(value >= 1e8 ? 2 : 3)} MHz` : '—';
    }

    function formatSWR(value) {
      return typeof value === 'number' && Number.isFinite(value) ? value.toFixed(2) : '—';
    }

    function renderScan(scan, name) {
      currentScan = scan;
      byId('scanEmpty').classList.add('hidden');
      const results = byId('scanResults');
      results.replaceChildren();
      const heading = document.createElement('h3');
      heading.textContent = `${name} · ${formatMHz(scan.start_hz)}–${formatMHz(scan.stop_hz)}`;
      results.append(heading);
      const metrics = document.createElement('div');
      metrics.className = 'metrics';
      metric(metrics, 'Best SWR', formatSWR(scan.analysis.swr));
      metric(metrics, 'Dip', formatMHz(scan.analysis.dip_hz));
      metric(metrics, '2:1 low', formatMHz(scan.analysis.bandwidth_2to1_low_hz));
      metric(metrics, '2:1 high', formatMHz(scan.analysis.bandwidth_2to1_high_hz));
      metric(metrics, 'R at dip', scan.analysis.resistance_ohms == null ? '—' : `${scan.analysis.resistance_ohms.toFixed(1)} Ω`);
      metric(metrics, 'X at dip', scan.analysis.reactance_ohms == null ? '—' : `${scan.analysis.reactance_ohms.toFixed(1)} Ω`);
      metric(metrics, 'Calibration', scan.calibration_state === 0 ? 'None' : scan.calibration_state === 2 ? 'Starter' : 'Applied');
      metric(metrics, 'Sweep points', String(scan.points.length));
      results.append(metrics);
      results.classList.remove('hidden');
      drawScanCharts(scan);
    }

    function canvasContext(canvas) {
      const ratio = window.devicePixelRatio || 1;
      const width = Math.max(280, canvas.clientWidth);
      const height = Math.max(180, canvas.clientHeight);
      canvas.width = Math.round(width * ratio);
      canvas.height = Math.round(height * ratio);
      const ctx = canvas.getContext('2d');
      ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
      ctx.clearRect(0, 0, width, height);
      return {ctx, width, height};
    }

    function drawLineChart(canvasId, series, xMin, xMax, yMin, yMax, xLabel, yLabel) {
      const config = {canvasId, series, xMin, xMax, yMin, yMax, xLabel, yLabel};
      lineChartConfigurations.set(canvasId, config);
      renderLineChart(config);
    }

    function renderLineChart(config) {
      const {canvasId, series, xMin, xMax, yMin, yMax, xLabel, yLabel} = config;
      const {ctx, width, height} = canvasContext(byId(canvasId));
      const colors = getComputedStyle(document.documentElement);
      const left = 48, right = 12, top = 14, bottom = 32;
      const plotW = width - left - right, plotH = height - top - bottom;
      ctx.font = '12px system-ui, sans-serif';
      ctx.strokeStyle = colors.getPropertyValue('--rule').trim();
      ctx.fillStyle = colors.getPropertyValue('--muted').trim();
      ctx.lineWidth = 1;
      for (let i = 0; i <= 4; i++) {
        const y = top + plotH * i / 4;
        ctx.beginPath(); ctx.moveTo(left, y); ctx.lineTo(width - right, y); ctx.stroke();
        ctx.fillText((yMax - (yMax - yMin) * i / 4).toFixed(1), 2, y + 4);
      }
      ctx.beginPath(); ctx.moveTo(left, top); ctx.lineTo(left, top + plotH); ctx.lineTo(width - right, top + plotH); ctx.stroke();
      ctx.fillStyle = colors.getPropertyValue('--muted').trim();
      ctx.fillText(xLabel, width - right - 58, height - 5);
      ctx.save(); ctx.translate(12, top + plotH / 2); ctx.rotate(-Math.PI / 2); ctx.fillText(yLabel, 0, 0); ctx.restore();
      const seriesColors = ['--trace', '--warn', '--good'].map(color => colors.getPropertyValue(color).trim());
      series.forEach((line, lineIndex) => {
        let started = false;
        ctx.strokeStyle = seriesColors[lineIndex % seriesColors.length];
        ctx.lineWidth = 2;
        ctx.beginPath();
        for (const point of line.points) {
          if (!Number.isFinite(point.x) || !Number.isFinite(point.y) || point.x < xMin || point.x > xMax) {
            started = false; continue;
          }
          const x = left + (point.x - xMin) / (xMax - xMin || 1) * plotW;
          const y = top + (yMax - point.y) / (yMax - yMin || 1) * plotH;
          if (!started) { ctx.moveTo(x, y); started = true; }
          else ctx.lineTo(x, y);
        }
        ctx.stroke();
        ctx.fillStyle = seriesColors[lineIndex % seriesColors.length];
        ctx.fillText(line.name, left + lineIndex * 100, top + 12);
      });
    }

    function drawSmith(points, canvasId = 'smithChart') {
      if (canvasId === 'smithChart') smithChartPoints = points;
      else advancedSmithChartPoints = points;
      const {ctx, width, height} = canvasContext(byId(canvasId));
      const radius = Math.min(width - 30, height - 30) / 2;
      const cx = width / 2, cy = height / 2;
      const colors = getComputedStyle(document.documentElement);
      ctx.strokeStyle = colors.getPropertyValue('--rule').trim(); ctx.lineWidth = 1;
      for (const fraction of [1, .75, .5, .25]) {
        ctx.beginPath(); ctx.arc(cx, cy, radius * fraction, 0, Math.PI * 2); ctx.stroke();
      }
      ctx.beginPath(); ctx.moveTo(cx - radius, cy); ctx.lineTo(cx + radius, cy); ctx.stroke();
      ctx.beginPath(); ctx.moveTo(cx, cy - radius); ctx.lineTo(cx, cy + radius); ctx.stroke();
      ctx.strokeStyle = colors.getPropertyValue('--trace').trim(); ctx.lineWidth = 2; ctx.beginPath();
      let started = false;
      for (const point of points) {
        if (!Number.isFinite(point.gamma_re) || !Number.isFinite(point.gamma_im)) { started = false; continue; }
        const x = cx + point.gamma_re * radius;
        const y = cy - point.gamma_im * radius;
        if (!started) { ctx.moveTo(x, y); started = true; } else ctx.lineTo(x, y);
      }
      ctx.stroke();
      ctx.fillStyle = colors.getPropertyValue('--trace').trim();
      for (const point of points) {
        if (!Number.isFinite(point.gamma_re) || !Number.isFinite(point.gamma_im)) continue;
        ctx.beginPath(); ctx.arc(cx + point.gamma_re * radius, cy - point.gamma_im * radius, 2.5, 0, Math.PI * 2); ctx.fill();
      }
    }

    function redrawCharts() {
      for (const config of lineChartConfigurations.values())
        if (byId(config.canvasId)) renderLineChart(config);
      if (smithChartPoints && byId('smithChart')) drawSmith(smithChartPoints);
      if (advancedSmithChartPoints && byId('advancedSmithChart'))
        drawSmith(advancedSmithChartPoints, 'advancedSmithChart');
    }

    function drawScanCharts(scan) {
      const points = scan.points || [];
      const xMin = scan.start_hz, xMax = scan.stop_hz;
      const swrMax = Math.min(20, Math.max(3, ...points.map(point => point.swr).filter(Number.isFinite)));
      drawLineChart('swrChart', [{name: 'SWR', points: points.map(point => ({x: point.frequency_hz, y: point.swr}))}], xMin, xMax, 1, swrMax, 'Frequency (Hz)', 'SWR');
      drawSmith(points);
      const rxMax = Math.max(50, ...points.flatMap(point => [Math.abs(point.resistance_ohms || 0), Math.abs(point.reactance_ohms || 0)]).filter(Number.isFinite));
      drawLineChart('rxChart', [
        {name: 'R (Ω)', points: points.map(point => ({x: point.frequency_hz, y: point.resistance_ohms}))},
        {name: 'X (Ω)', points: points.map(point => ({x: point.frequency_hz, y: point.reactance_ohms}))}
      ], xMin, xMax, -rxMax, rxMax, 'Frequency (Hz)', 'Ohms');
    }

    function h4ProtocolLines(output, expectedHeader) {
      const lines = output.replace(/\r/g, '').split('\n').map(line => line.trim()).filter(Boolean);
      if (lines[0] && lines[0].startsWith('DTAPI/1 ERR '))
        throw new Error(`NanoVNA-H4 rejected the request: ${lines[0].slice(12)}`);
      if (lines[0] !== expectedHeader || lines[lines.length - 1] !== 'END')
        throw new Error('NanoVNA-H4 returned an invalid DTAPI response.');
      return lines.slice(1, -1);
    }

    function h4Integer(value) {
      const parsed = Number(value);
      if (!Number.isSafeInteger(parsed)) throw new Error('NanoVNA-H4 returned a non-integer value.');
      return parsed;
    }

    function parseDipstickConfig(output) {
      const entries = [];
      const seen = new Set();
      for (const line of h4ProtocolLines(output, 'DTAPI/1 CONFIG')) {
        const fields = line.split(',');
        if (fields.length !== 3 || fields[0] !== 'C' ||
            !['theme', 'brightness', 'screen', 'jog', 'reference', 'region',
              'generator', 'connection', 'serial_speed'].includes(fields[1]) ||
            seen.has(fields[1]))
          throw new Error('NanoVNA-H4 returned an invalid configuration field.');
        const value = h4Integer(fields[2]);
        if (value < 0 || value > 0xffffffff) throw new Error('NanoVNA-H4 returned an invalid setting value.');
        seen.add(fields[1]);
        entries.push({name: fields[1], value});
      }
      return entries;
    }

    async function runFeatureCommand(command) {
      const result = await h4Api('/api/v1/command', 'POST', {command}, H4_REQUEST_TIMEOUT_MS);
      let output = result.output || '';
      const lines = output.replace(/\r/g, '').split('\n');
      if (lines[0] && lines[0].trim() === command) lines.shift();
      return lines.join('\n').trim();
    }

    function renderDipstickConfig(entries) {
      const target = byId('configFields');
      target.replaceChildren();
      const table = document.createElement('table');
      table.className = 'results-list dipstick-config-table';
      const head = document.createElement('thead');
      const heading = document.createElement('tr');
      for (const text of ['Setting', 'Current value', 'New value']) {
        const cell = document.createElement('th');
        cell.textContent = text;
        heading.append(cell);
      }
      head.append(heading);
      table.append(head);
      const body = document.createElement('tbody');
      for (const entry of entries) {
        const row = document.createElement('tr');
        const name = document.createElement('th');
        name.scope = 'row';
        name.textContent = entry.name;
        const current = document.createElement('td');
        current.textContent = String(entry.value);
        const value = document.createElement('td');
        const input = document.createElement('input');
        input.type = 'number';
        input.min = '0';
        input.max = '4294967295';
        input.step = '1';
        input.value = String(entry.value);
        input.id = `dipstick-setting-${entry.name}`;
        input.setAttribute('aria-label', `New ${entry.name} value`);
        const save = document.createElement('button');
        save.type = 'button';
        save.className = 'action-button';
        save.dataset.configField = entry.name;
        save.textContent = 'Save';
        value.append(input, save);
        row.append(name, current, value);
        body.append(row);
      }
      table.append(body);
      target.append(table);
      byId('configStatus').textContent = `Loaded ${entries.length} NanoVNA-H4 setting(s).`;
    }

    async function loadDipstickConfig() {
      const entries = parseDipstickConfig(await runFeatureCommand('dtapi config'));
      renderDipstickConfig(entries);
    }

    async function saveDipstickConfig(field) {
      const input = byId(`dipstick-setting-${field}`);
      if (!input || !['theme', 'brightness', 'screen', 'jog', 'reference', 'region',
                      'generator', 'connection', 'serial_speed'].includes(field))
        throw new Error('Unsupported NanoVNA-H4 configuration field.');
      const value = Number(input.value);
      if (!Number.isSafeInteger(value) || value < 0 || value > 0xffffffff)
        throw new Error('Enter a non-negative integer setting value.');
      if (!window.confirm(`Save NanoVNA-H4 setting ${field} = ${value}? The firmware validates and stores this setting.`)) return;
      byId('configStatus').textContent = `Saving ${field}…`;
      const entries = parseDipstickConfig(await runFeatureCommand(`dtapi config set ${field} ${value}`));
      if (!entries.some(entry => entry.name === field && entry.value === value))
        throw new Error('NanoVNA-H4 did not confirm the requested configuration value.');
      await loadDipstickConfig();
      notice(`NanoVNA-H4 setting ${field} saved.`, 'good');
    }

    function readChartRequest() {
      const type = byId('chartKind').value;
      const start = Number(byId('chartStartHz').value);
      const stop = Number(byId('chartStopHz').value);
      const points = Number(byId('chartPoints').value);
      if (!['swr', 'smith', 'rx', 'loss'].includes(type)) throw new Error('Choose a supported chart type.');
      if (!Number.isSafeInteger(start) || !Number.isSafeInteger(stop) ||
          start < 50000 || stop <= start || stop > 3000000000)
        throw new Error('Enter a frequency range from 50 kHz to 3 GHz with stop above start.');
      if (!Number.isInteger(points) || points < 2 || points > 201)
        throw new Error('Chart points must be between 2 and 201.');
      return {type, start, stop, points};
    }

    function parseDipstickChart(output, request) {
      const records = h4ProtocolLines(output, 'DTAPI/1 CHART');
      const chart = {type: '', start_hz: request.start, stop_hz: request.stop, points: []};
      let haveState = false, haveAnalysis = false;
      for (const line of records) {
        const fields = line.split(',');
        if (fields[0] === 'T' && fields.length === 2) {
          chart.type = fields[1];
        } else if (fields[0] === 'S' && fields.length === 7) {
          const pointCount = h4Integer(fields[1]);
          chart.start_hz = h4Integer(fields[5]);
          chart.stop_hz = h4Integer(fields[6]);
          if (pointCount !== request.points || chart.start_hz !== request.start || chart.stop_hz !== request.stop)
            throw new Error('NanoVNA-H4 chart range or point count did not match the request.');
          haveState = true;
        } else if (fields[0] === 'A' && fields.length === 8) {
          fields.slice(1).forEach(h4Integer);
          haveAnalysis = true;
        } else if (fields[0] === 'P') {
          const index = h4Integer(fields[1]);
          const frequency = h4Integer(fields[2]);
          if (index !== chart.points.length || frequency < request.start || frequency > request.stop)
            throw new Error('NanoVNA-H4 chart contains an invalid sample index or frequency.');
          if (request.type === 'loss' && fields.length === 4) {
            chart.points.push({frequency_hz: frequency, loss_db: h4Integer(fields[3]) / 100});
          } else if (request.type !== 'loss' && fields.length === 8) {
            chart.points.push({
              frequency_hz: frequency,
              swr: h4Integer(fields[3]) / 100,
              gamma_re: h4Integer(fields[4]) / 10000,
              gamma_im: h4Integer(fields[5]) / 10000,
              resistance_ohms: h4Integer(fields[6]) / 10,
              reactance_ohms: h4Integer(fields[7]) / 10
            });
          } else {
            throw new Error('NanoVNA-H4 chart sample has an invalid format.');
          }
        } else {
          throw new Error('NanoVNA-H4 chart contains an unknown data record.');
        }
      }
      if (chart.type !== request.type || chart.points.length !== request.points ||
          (request.type === 'loss' ? haveState || haveAnalysis : !haveState || !haveAnalysis))
        throw new Error('NanoVNA-H4 chart response is incomplete or has the wrong type.');
      return chart;
    }

    function drawAdvancedChart(chart) {
      const lineCanvas = byId('advancedChartCanvas');
      const smithCanvas = byId('advancedSmithChart');
      if (chart.type === 'smith') {
        lineChartConfigurations.delete('advancedChartCanvas');
        lineCanvas.classList.add('hidden');
        smithCanvas.classList.remove('hidden');
        drawSmith(chart.points, 'advancedSmithChart');
        return;
      }
      advancedSmithChartPoints = null;
      smithCanvas.classList.add('hidden');
      lineCanvas.classList.remove('hidden');
      if (chart.type === 'swr') {
        const maximum = Math.max(3, ...chart.points.map(point => point.swr));
        drawLineChart('advancedChartCanvas', [{name: 'SWR', points: chart.points.map(point => ({x: point.frequency_hz, y: point.swr}))}], chart.start_hz, chart.stop_hz, 1, maximum, 'Frequency (Hz)', 'SWR');
      } else if (chart.type === 'rx') {
        const maximum = Math.max(50, ...chart.points.flatMap(point => [Math.abs(point.resistance_ohms), Math.abs(point.reactance_ohms)]));
        drawLineChart('advancedChartCanvas', [
          {name: 'R (Ω)', points: chart.points.map(point => ({x: point.frequency_hz, y: point.resistance_ohms}))},
          {name: 'X (Ω)', points: chart.points.map(point => ({x: point.frequency_hz, y: point.reactance_ohms}))}
        ], chart.start_hz, chart.stop_hz, -maximum, maximum, 'Frequency (Hz)', 'Ohms');
      } else {
        const values = chart.points.map(point => point.loss_db);
        const minimum = Math.min(0, ...values), maximum = Math.max(0, ...values);
        drawLineChart('advancedChartCanvas', [{name: 'S21 (dB)', points: chart.points.map(point => ({x: point.frequency_hz, y: point.loss_db}))}], chart.start_hz, chart.stop_hz, minimum - 1, maximum + 1, 'Frequency (Hz)', 'dB');
      }
    }

    async function runDipstickChart(type) {
      const request = readChartRequest();
      if (type) {
        request.type = type;
        byId('chartKind').value = type;
      }
      byId('chartStatus').textContent = `Running ${request.type} chart on the NanoVNA-H4…`;
      const output = await runFeatureCommand(`dtapi chart ${request.type} ${request.start} ${request.stop} ${request.points}`);
      const chart = parseDipstickChart(output, request);
      drawAdvancedChart(chart);
      byId('chartStatus').textContent = `${request.type.toUpperCase()} chart complete · ${chart.points.length} points · ${formatMHz(chart.start_hz)}–${formatMHz(chart.stop_hz)}.`;
      byId('advancedOutput').classList.add('hidden');
      notice(`${request.type.toUpperCase()} chart complete.`, 'good');
    }

    async function runAdvancedAction(action) {
      if (['swr', 'smith', 'rx', 'loss'].includes(action)) return runDipstickChart(action);
      if (action === 'coax') return coax('open');
      if (action === 'filter') return runFilterCheck();
      if (action === 'choke') return runChokeCheck();
      throw new Error('This Advanced NanoVNA-H4 action is not supported by this Companion build.');
    }

    async function runFilterCheck() {
      const request = readChartRequest();
      byId('advancedStatus').textContent = 'Running Filter Check…';
      const output = await runFeatureCommand(`dtapi filter ${request.start} ${request.stop} ${request.points}`);
      const records = h4ProtocolLines(output, 'DTAPI/1 FILTER');
      const filter = records.find(line => line.startsWith('F,'));
      const samples = records.filter(line => line.startsWith('P,'));
      const fields = filter ? filter.split(',') : [];
      if (fields.length !== 7 || samples.length !== request.points)
        throw new Error('NanoVNA-H4 returned an incomplete Filter Check result.');
      const numeric = fields.slice(1).map(h4Integer);
      byId('advancedOutput').textContent = `Filter type: ${numeric[0]}\nPeak: ${(numeric[1] / 100).toFixed(2)} dB at ${formatMHz(numeric[2])}\nNotch: ${formatMHz(numeric[3])}\nPass range: ${formatMHz(numeric[4])}–${formatMHz(numeric[5])}\nSamples: ${samples.length}`;
      byId('advancedOutput').classList.remove('hidden');
      byId('advancedStatus').textContent = 'Filter Check complete.';
      const points = samples.map((line, index) => {
        const values = line.split(',');
        if (values.length !== 4 || h4Integer(values[1]) !== index) throw new Error('Invalid Filter Check sample.');
        return {x: h4Integer(values[2]), y: h4Integer(values[3]) / 100};
      });
      if (byId('advancedChartCanvas')) {
        byId('advancedSmithChart').classList.add('hidden');
        byId('advancedChartCanvas').classList.remove('hidden');
        advancedSmithChartPoints = null;
        const values = points.map(point => point.y);
        drawLineChart('advancedChartCanvas', [{name: 'S21 (dB)', points}], request.start, request.stop, Math.min(0, ...values) - 1, Math.max(0, ...values) + 1, 'Frequency (Hz)', 'dB');
      }
      notice('Filter Check complete.', 'good');
    }

    async function runChokeCheck() {
      byId('advancedStatus').textContent = 'Running Choke Check…';
      const records = h4ProtocolLines(await runFeatureCommand('dtapi choke'), 'DTAPI/1 CHOKE');
      const lines = records.map(line => {
        const fields = line.split(',');
        if (fields.length !== 6 || fields[0] !== 'P') throw new Error('NanoVNA-H4 returned an invalid Choke Check record.');
        const valid = h4Integer(fields[3]) !== 0;
        const loss = h4Integer(fields[4]) / 100;
        const impedance = h4Integer(fields[5]);
        return `${fields[2]}: ${valid ? `${loss.toFixed(2)} dB loss · ${impedance} Ω` : 'no valid reading'}`;
      });
      byId('advancedOutput').textContent = lines.length ? lines.join('\n') : 'No Choke Check results were returned.';
      byId('advancedOutput').classList.remove('hidden');
      byId('advancedStatus').textContent = `Choke Check complete · ${lines.length} band(s).`;
      notice('Choke Check complete.', 'good');
    }

    async function scanSelected(multi = false) {
      const bandValue = byId('bandSelect').value;
      const regionValue = byId('regionSelect').value;
      const modeValue = byId('modeSelect').value;
      const bandId = bandValue === '' ? -1 : Number(bandValue);
      const regionId = regionValue === '' ? -1 : Number(regionValue);
      const modeId = modeValue === '' ? -1 : Number(modeValue);
      const points = Number(byId('points').value);
      const startValue = byId('scanStart').value.trim(), stopValue = byId('scanStop').value.trim();
      if (!multi && (!Number.isInteger(bandId) || bandId < 0 || bandId >= 32)) throw new Error('Choose a band profile first.');
      if (!Number.isInteger(regionId) || regionId < 1 || regionId > 3 || !Number.isInteger(modeId) || modeId < 0 || modeId >= 8) throw new Error('Choose a region and mode.');
      if (!Number.isInteger(points) || points < 2 || points > 201) throw new Error('Sweep points must be between 2 and 201.');
      const request = {region_id: regionId, mode_id: modeId, points};
      if (multi) {
        request.band_ids = Array.from(byId('multiBands').selectedOptions, option => Number(option.value));
        if (request.band_ids.length === 0 || request.band_ids.length > 10) throw new Error('Select between 1 and 10 bands.');
        if (points > 51) throw new Error('Multi-scan is limited to 51 points per band.');
        if (startValue || stopValue) throw new Error('Frequency limits apply to single-band scans only.');
      } else {
        request.band_id = bandId;
        if (Boolean(startValue) !== Boolean(stopValue)) throw new Error('Enter both start and stop frequencies, or leave both blank.');
        if (startValue) {
          request.start_hz = Number(startValue);
          request.stop_hz = Number(stopValue);
          if (!Number.isSafeInteger(request.start_hz) || !Number.isSafeInteger(request.stop_hz)) throw new Error('Frequencies must be integer Hz values.');
        }
      }
      notice(multi ? 'Running multi-scan…' : 'Scanning selected band…');
      const requestTimeout = multi
        ? H4_REQUEST_TIMEOUT_MS * request.band_ids.length
        : H4_REQUEST_TIMEOUT_MS;
      const data = await h4Api('/api/v1/scan', 'POST', request, requestTimeout);
      if (multi) {
        const target = byId('scanResults');
        target.replaceChildren();
        for (const scan of data.scans) {
          const heading = document.createElement('h3');
          heading.textContent = `${bandNames.get(scan.band_id) || `Band ${scan.band_id}`} · SWR ${formatSWR(scan.analysis.swr)} · dip ${formatMHz(scan.analysis.dip_hz)}`;
          target.append(heading);
        }
        target.classList.remove('hidden'); byId('scanEmpty').classList.add('hidden');
        currentScan = null;
        lineChartConfigurations.clear();
        smithChartPoints = null;
        for (const id of ['swrChart', 'smithChart', 'rxChart']) canvasContext(byId(id));
        notice(`Multi-scan complete: ${data.scans.length} bands.`, 'good');
      } else {
        const scan = data.scan;
        renderScan(scan, bandNames.get(scan.band_id) || `Band ${scan.band_id}`);
        notice('Scan complete.', 'good');
      }
      await connectRefreshState();
    }

    async function connectRefreshState() {
      capabilities = await api('/api/v1/capabilities', 'GET', undefined,
                               CAPABILITY_REQUEST_TIMEOUT_MS);
      const selectedBand = byId('calRange').querySelector('option[value="3"]');
      selectedBand.disabled = capabilities.selected.band_id < 0;
      await refreshCalibration();
    }

    async function tune() {
      const rawFrequency = byId('tuneFrequency').value.trim();
      const frequency = Number(rawFrequency);
      if (!rawFrequency || !Number.isSafeInteger(frequency) || frequency < 50000 || frequency > 3000000000) throw new Error('Enter a frequency between 50,000 and 3,000,000,000 Hz.');
      const result = await h4Api('/api/v1/tune', 'POST', {frequency_hz: frequency});
      const target = byId('tuneResult'); target.replaceChildren();
      metric(target, 'SWR', formatSWR(result.swr));
      metric(target, 'Resistance', result.resistance_ohms == null ? '—' : `${result.resistance_ohms.toFixed(1)} Ω`);
      metric(target, 'Reactance', result.reactance_ohms == null ? '—' : `${result.reactance_ohms.toFixed(1)} Ω`);
      metric(target, 'Calibration', result.calibration_state === 0 ? 'None' : result.calibration_state === 2 ? 'Starter' : 'Applied');
      notice(`Tune measurement complete at ${formatMHz(result.frequency_hz)}.`, 'good');
    }

    function renderCalibration() {
      if (!calibration) return;
      const stepName = ['OPEN', 'SHORT', 'LOAD'][calibration.step] || 'Complete';
      const stateName = calibration.complete ? 'complete' : calibrationActive ? `ready for ${stepName}` : 'not started in this browser session';
      byId('calState').textContent = `Range ${calibration.range} · ${stateName} · ${formatMHz(calibration.start_hz)}–${formatMHz(calibration.stop_hz)} · flags 0x${calibration.flags.toString(16)}`;
      byId('calStep').textContent = calibration.complete ? 'Calibration complete' : `Collect ${stepName}`;
      byId('calStep').disabled = !calibrationActive || calibration.complete || calibration.step > 2 || busyGroups.has('device');
      byId('calAbort').disabled = !calibrationActive || busyGroups.has('device');
    }

    async function refreshCalibration() {
      calibration = await h4Api('/api/v1/calibration');
      if (calibration.complete) calibrationActive = false;
      else calibrationActive = calibration.active;
      renderCalibration();
    }

    async function calibrationAction(action, range) {
      const labels = {begin: 'begin a new calibration', open: 'measure the OPEN standard', short: 'measure the SHORT standard', load: 'measure the LOAD standard', abort: 'abort calibration'};
      if (!window.confirm(`Confirm: ${labels[action]}? Connect the correct standard to PORT 1 before continuing.`)) return;
      const body = {action, confirm: true};
      if (action === 'begin') body.range = range;
      calibration = await h4Api('/api/v1/calibration', 'POST', body);
      calibrationActive = calibration.active && !calibration.complete;
      renderCalibration();
      notice(`Calibration ${action} completed.`, 'good');
    }

    async function measureCable() {
      const result = await h4Api('/api/v1/cable', 'POST');
      const target = byId('cableResult'); target.replaceChildren();
      metric(target, 'Flags', `0x${result.flags.toString(16)}`);
      metric(target, 'Delay', `${(result.delay_ps / 1000).toFixed(2)} ns`);
      metric(target, 'Low-band loss', result.loss_low_db == null ? '—' : `${result.loss_low_db.toFixed(2)} dB`);
      metric(target, 'High-band loss', result.loss_high_db == null ? '—' : `${result.loss_high_db.toFixed(2)} dB`);
      const list = document.createElement('p');
      list.textContent = result.loss_points.map(point => `${formatMHz(point.frequency_hz)}: ${point.loss_db == null ? '—' : `${point.loss_db.toFixed(2)} dB`}`).join(' · ');
      target.append(list);
      notice('Cable Check complete.', 'good');
    }

    async function coax(action) {
      const result = await h4Api('/api/v1/coax', 'POST', {action});
      const target = byId('coaxResult'); target.replaceChildren();
      metric(target, 'Z₀', result.z0_ohms == null ? '—' : `${result.z0_ohms.toFixed(2)} Ω`);
      metric(target, 'Delay', `${(result.delay_ps / 1000).toFixed(2)} ns`);
      metric(target, 'Frequency range', `${formatMHz(result.low_hz)}–${formatMHz(result.high_hz)}`);
      metric(target, 'Flags', `0x${result.flags.toString(16)}`);
      notice(`Coax ${action.toUpperCase()} measurement complete.`, 'good');
    }

    async function refreshSavedResults() {
      const data = await h4Api('/api/v1/results');
      const body = byId('resultsBody'); body.replaceChildren();
      for (const item of data.results) {
        const row = document.createElement('tr');
        const selectCell = document.createElement('td');
        const checkbox = document.createElement('input'); checkbox.type = 'checkbox'; checkbox.checked = selectedSaved.has(item.sequence);
        checkbox.setAttribute('aria-label', `Select saved result ${item.sequence} for comparison`);
        checkbox.addEventListener('change', () => checkbox.checked ? selectedSaved.add(item.sequence) : selectedSaved.delete(item.sequence));
        selectCell.append(checkbox);
        const seq = document.createElement('td'); seq.textContent = String(item.sequence);
        const band = document.createElement('td'); band.textContent = bandNames.get(item.band_id) || `Band ${item.band_id}`;
        const swr = document.createElement('td'); swr.textContent = formatSWR(item.swr);
        const dip = document.createElement('td'); dip.textContent = formatMHz(item.dip_hz);
        const actions = document.createElement('td');
        const view = document.createElement('button'); view.type = 'button'; view.className = 'action-button'; view.textContent = 'View'; view.addEventListener('click', () => withBusy(() => showSaved(item.sequence)));
        const remove = document.createElement('button'); remove.type = 'button'; remove.className = 'action-button'; remove.textContent = 'Delete'; remove.addEventListener('click', () => withBusy(() => deleteSaved(item.sequence)));
        actions.append(view, remove); row.append(selectCell, seq, band, swr, dip, actions); body.append(row);
      }
      if (!data.results.length) {
        const row = document.createElement('tr'), cell = document.createElement('td');
        cell.colSpan = 6; cell.textContent = 'No saved results on the NanoVNA-H4.'; row.append(cell); body.append(row);
      }
    }

    function renderSaved(records, title) {
      lineChartConfigurations.delete('savedChart');
      const target = byId('savedDetails'); target.replaceChildren();
      const heading = document.createElement('h3'); heading.textContent = title; target.append(heading);
      const metrics = document.createElement('div'); metrics.className = 'metrics'; target.append(metrics);
      for (const record of records) {
        metric(metrics, `Sequence ${record.sequence}`, `${bandNames.get(record.band_id) || `Band ${record.band_id}`} · SWR ${formatSWR(record.swr)} · dip ${formatMHz(record.dip_hz)}`);
      }
      const lines = records.filter(record => Array.isArray(record.swr_curve)).map(record => ({
        name: `#${record.sequence}`,
        points: record.swr_curve.map((swr, index) => ({
          x: record.start_hz + index * (record.stop_hz - record.start_hz) / Math.max(1, record.swr_curve.length - 1), y: swr
        }))
      }));
      if (lines.length) {
        const canvas = document.createElement('canvas'); canvas.id = 'savedChart'; canvas.setAttribute('aria-label', 'Saved SWR curves comparison'); target.append(canvas);
        const low = Math.min(...records.map(record => record.start_hz));
        const high = Math.max(...records.map(record => record.stop_hz));
        const max = Math.min(20, Math.max(3, ...lines.flatMap(line => line.points.map(point => point.y).filter(Number.isFinite))));
        drawLineChart('savedChart', lines, low, high, 1, max, 'Frequency (Hz)', 'SWR');
      }
    }

    async function showSaved(sequence) {
      const data = await h4Api(`/api/v1/results?seq=${encodeURIComponent(sequence)}`);
      renderSaved(data.results, `Saved result ${sequence}`);
      notice(`Loaded saved result ${sequence}.`, 'good');
    }

    async function deleteSaved(sequence) {
      if (!window.confirm(`Delete saved result ${sequence} from NanoVNA-H4 flash? This cannot be undone.`)) return;
      await h4Api(`/api/v1/results?seq=${encodeURIComponent(sequence)}&confirm=true`, 'DELETE');
      selectedSaved.delete(sequence);
      await refreshSavedResults();
      lineChartConfigurations.delete('savedChart');
      byId('savedDetails').replaceChildren();
      notice(`Deleted saved result ${sequence}.`, 'good');
    }

    async function saveCurrent() {
      if (!window.confirm('Save the current valid Antenna Check analysis in NanoVNA-H4 flash?')) return;
      const result = await h4Api('/api/v1/results', 'POST', {action: 'save', confirm: true});
      await refreshSavedResults();
      notice(`Saved result ${result.sequence}.`, 'good');
    }

    async function compareSaved() {
      const sequences = Array.from(selectedSaved);
      if (sequences.length !== 2) throw new Error('Select exactly two saved results to compare.');
      const data = await h4Api(`/api/v1/results?compare=${sequences[0]}&with=${sequences[1]}`);
      renderSaved(data.results, `Comparison: ${sequences[0]} and ${sequences[1]}`);
      notice('Saved curves loaded for comparison.', 'good');
    }

    async function runCommand(command) {
      const value = command === undefined ? byId('command').value.trim() : command;
      if (!value) throw new Error('Enter an allow-listed NanoVNA-H4 command.');
      const result = await h4Api('/api/v1/command', 'POST', {command: value});
      byId('commandOutput').textContent = result.output;
      notice(`Command completed: ${result.command}`, 'good');
    }


    async function uploadFirmware() {
      const file = byId('firmware').files[0];
      if (!file) throw new Error('Select an ESP32 .bin firmware image first.');
      if (!file.name.toLowerCase().endsWith('.bin')) throw new Error('OTA accepts a .bin firmware image.');
      if (!window.confirm(`Upload ${file.name} to the ESP32 and restart it?`)) return;
      const response = await fetchWithTimeout('/api/v1/ota', {
        method: 'POST',
        headers: {'Authorization': `Bearer ${authToken}`, 'Content-Type': 'application/octet-stream'},
        body: file
      }, 120000);
      const payload = await response.json().catch(() => ({}));
      if (!response.ok) throw new Error(payload.error || `OTA failed (${response.status})`);
      notice('Firmware uploaded. The ESP32 is restarting; reconnect to the access point shortly.', 'good');
    }

    async function changeUartBaud() {
      const baud = Number(byId('uartBaud').value);
      const result = await api('/api/v1/uart/baud', 'POST', {baud, persist: true});
      byId('uartBaud').value = String(result.uart_baud);
      byId('uartBaudStatus').textContent = 'ESP32 UART setting saved across restarts; make sure it matches the NanoVNA-H4.';
      notice('ESP32 UART setting saved; ensure that it matches the NanoVNA-H4.', 'good');
      await loadCapabilities(true);
    }

    function dfuSeCrc32(bytes, length) {
      let crc = 0xffffffff;
      for (let i = 0; i < length; i++) {
        crc ^= bytes[i];
        for (let bit = 0; bit < 8; bit++)
          crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
      }
      return crc >>> 0;
    }

    function parseDfuSeImage(bytes) {
      const suffixSize = 16;
      const targetHeaderSize = 274;
      if (bytes.length < 11 + targetHeaderSize + suffixSize)
        throw new Error('DfuSe image is truncated.');
      const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
      const text = (offset, length) => String.fromCharCode(...bytes.subarray(offset, offset + length));
      const suffixStart = bytes.length - suffixSize;
      if (text(0, 5) !== 'DfuSe' || bytes[5] !== 1 ||
          view.getUint32(6, true) !== suffixStart || bytes[10] !== 1)
        throw new Error('Unsupported or malformed DfuSe header.');
      if (view.getUint16(suffixStart + 6, true) !== 0x011a ||
          text(suffixStart + 8, 3) !== 'UFD' || bytes[suffixStart + 11] !== suffixSize)
        throw new Error('DfuSe suffix is invalid.');
      if (view.getUint32(suffixStart + 12, true) !==
          dfuSeCrc32(bytes, bytes.length - 4))
        throw new Error('DfuSe CRC check failed; select an uncorrupted firmware file.');

      const targetStart = 11;
      if (text(targetStart, 6) !== 'Target' || bytes[targetStart + 6] !== 0)
        throw new Error('DfuSe must contain one default STM32 target.');
      const targetNamed = view.getUint32(targetStart + 7, true);
      if (targetNamed > 1) throw new Error('DfuSe target metadata is invalid.');
      const targetSize = view.getUint32(targetStart + 266, true);
      const elementCount = view.getUint32(targetStart + 270, true);
      if (elementCount === 0 || elementCount > STM32_MAX_SEGMENTS)
        throw new Error(`DfuSe must contain 1–${STM32_MAX_SEGMENTS} image segments.`);

      const segments = [];
      let cursor = targetStart + targetHeaderSize;
      let totalSize = 0;
      let previousEnd = STM32_FLASH_BASE;
      for (let i = 0; i < elementCount; i++) {
        if (cursor + 8 > suffixStart) throw new Error('DfuSe element header is truncated.');
        const address = view.getUint32(cursor, true);
        const size = view.getUint32(cursor + 4, true);
        const dataOffset = cursor + 8;
        const end = address + size;
        if (size === 0 || !Number.isSafeInteger(end) || end > 0xffffffff ||
            address < STM32_FLASH_BASE || address < previousEnd ||
            end > STM32_FLASH_BASE + STM32_MAX_IMAGE_SIZE ||
            size > STM32_MAX_IMAGE_SIZE - totalSize || dataOffset + size > suffixStart)
          throw new Error('DfuSe contains an invalid, overlapping, or out-of-range segment.');
        segments.push({address, size, dataOffset});
        previousEnd = end;
        totalSize += size;
        cursor = dataOffset + size;
      }
      if (cursor !== suffixStart || cursor - targetStart - targetHeaderSize !== targetSize)
        throw new Error('DfuSe target size does not match its image segments.');
      if (segments[0].address !== STM32_FLASH_BASE || segments[0].size < 8)
        throw new Error('DfuSe application must start with reset vectors at 0x08000000.');
      if (totalSize < 8 || totalSize > STM32_MAX_IMAGE_SIZE)
        throw new Error('STM32 image must be between 8 bytes and 248 KiB.');
      return {segments, totalSize};
    }

    async function prepareStm32Image(file) {
      const filename = file.name.toLowerCase();
      if (filename.endsWith('.bin'))
        return {body: file, format: 'bin', imageSize: file.size};
      if (!filename.endsWith('.dfu'))
        throw new Error('Select a raw .bin or DfuSe .dfu STM32 image.');
      if (file.size > STM32_MAX_DFUSE_SIZE)
        throw new Error('DfuSe image exceeds the STM32 size limit.');

      const bytes = new Uint8Array(await file.arrayBuffer());
      const image = parseDfuSeImage(bytes);
      const header = new Uint8Array(8 + image.segments.length * 8);
      header.set([0x48, 0x34, 0x46, 0x57, 1, image.segments.length, 0, 0]);
      const view = new DataView(header.buffer);
      for (let i = 0; i < image.segments.length; i++) {
        const entry = 8 + i * 8;
        view.setUint32(entry, image.segments[i].address, true);
        view.setUint32(entry + 4, image.segments[i].size, true);
      }
      const parts = [header];
      for (const segment of image.segments)
        parts.push(file.slice(segment.dataOffset, segment.dataOffset + segment.size));
      return {
        body: new Blob(parts, {type: 'application/vnd.nanovna.stm32-image'}),
        format: 'sparse-v1',
        imageSize: image.totalSize
      };
    }

    async function uploadStm32Firmware() {
      const file = byId('stm32FirmwareFile').files[0];
      if (!file) throw new Error('Select an STM32F303 .bin or DfuSe .dfu firmware image first.');
      const image = await prepareStm32Image(file);
      if (image.imageSize < 8 || image.imageSize > STM32_MAX_IMAGE_SIZE) throw new Error('STM32 image must be between 8 bytes and 248 KiB.');
      if (!window.confirm(`Flash ${file.name} (${image.imageSize} firmware bytes) to the STM32F303? Keep both boards powered. Only image pages will be changed; bytes outside image segments are preserved.`)) return;

      byId('stm32FlashStatus').textContent = `Uploading ${file.name}; do not disconnect or power off the boards.`;
      try {
        const headers = {
          'Authorization': `Bearer ${authToken}`,
          'Content-Type': image.format === 'sparse-v1'
            ? 'application/vnd.nanovna.stm32-image' : 'application/octet-stream',
          'X-Confirm-STM32-Update': 'true'
        };
        if (image.format === 'sparse-v1') headers['X-STM32-Image-Format'] = image.format;
        const response = await fetchWithTimeout('/api/v1/stm32/firmware', {
          method: 'POST',
          headers,
          body: image.body
        }, 180000);
        const payload = await response.json().catch(() => ({}));
        if (!response.ok) throw new Error(payload.error || `STM32 update failed (${response.status})`);
        if (payload.ok !== true || payload.verified !== true || payload.bytes !== image.imageSize)
          throw new Error('STM32 update finished without matching read-back verification.');
        byId('stm32FlashStatus').textContent = `STM32 firmware read-back verified (${payload.bytes} bytes); NanoVNA-H4 application reset requested.`;
        notice('STM32 firmware upload and verification completed.', 'good');
        await loadCapabilities(true);
      } catch (error) {
        byId('stm32FlashStatus').textContent = `STM32 firmware update failed: ${error.message}`;
        throw error;
      }
    }

    async function stm32Action(mode) {
      const bootloader = mode === 'bootloader';
      const action = bootloader ? 'reset the NanoVNA-H4 into the STM32 system-memory bootloader' : 'reset the NanoVNA-H4 into its application';
      if (!window.confirm(`Confirm: ${action}? This will interrupt NanoVNA-H4 measurements.`)) return;
      await api(`/api/v1/stm32/${mode}`, 'POST', {confirm: true});
      notice(bootloader
        ? 'NanoVNA-H4 entered STM32 system-memory boot mode. Use the firmware update section to upload an image.'
        : 'NanoVNA-H4 application reset requested.', 'good');
    }

    byId('connectForm').addEventListener('submit', event => { event.preventDefault(); withBusy(login, 'auth'); });
    byId('wikiShortcut').addEventListener('click', event => {
      const app = sdApplications.find(item => item.id === 'wiki');
      if (!app) return;
      event.preventDefault();
      withBusy(() => openSdApp(app), 'apps');
    });
    byId('dipdeskShortcut').addEventListener('click', event => {
      const app = sdApplications.find(item => item.id === 'dipdesk');
      if (!app) return;
      event.preventDefault();
      withBusy(() => openSdApp(app), 'apps');
    });
    updateSdAppShortcuts();
    byId('sdAppClose').addEventListener('click', closeSdApp);
    byId('sdAppFullscreen').addEventListener('click', () => {
      sdAppWindowControls.toggle();
    });
    byId('sdAppOpenNewTab').addEventListener('click', () => {
      const app = sdApplications.find(item => item.id === activeSdAppId);
      if (app && !openSdAppInNewTab(app.id))
        notice('The browser blocked the new tab. Allow pop-ups for this WebGUI and try again.', 'error');
    });
    byId('logoutLink').addEventListener('click', event => {
      event.preventDefault();
      withBusy(logout, 'auth');
    });
    byId('themeSelect').addEventListener('change', event => {
      applyTheme(event.target.value);
      applySelectedSdTheme(event.target.value);
    });
    byId('fontSizeSelect').addEventListener('change', event => {
      setWebguiFontSize(event.target.value);
    });
    byId('assetRetry').addEventListener('click', () => {
      if (sdAssetsReady && sdThemeIndex) applySelectedSdTheme(byId('themeSelect').value);
      else loadCompanionAssets();
    });
    byId('assetCacheRefresh').addEventListener('click', () => {
      reloadCompanionAssetsFromSd().catch(error => notice(error.message || String(error), 'error'));
    });
    byId('wifiScan').addEventListener('click', () => withBusy(scanWifiNetworks, 'wifi'));
    byId('wifiNetworkSelect').addEventListener('change', selectWifiNetwork);
    byId('wifiConnect').addEventListener('click', () => withBusy(connectWifi, 'wifi'));
    byId('wifiRefresh').addEventListener('click', () => withBusy(refreshWifiStatus, 'wifi'));
    byId('wifiForget').addEventListener('click', () => withBusy(forgetWifi, 'wifi'));
    byId('boardInfoRefresh').addEventListener('click', () => withBusy(loadBoardInfo, 'board'));
    byId('boardInfoPanel').addEventListener('toggle', () => {
      if (byId('boardInfoPanel').open && byId('boardInfoStatus').textContent.startsWith('Open this section'))
        withBusy(loadBoardInfo, 'board');
    });
    byId('batteryRefresh').addEventListener('click', () => withBusy(loadBatteryStatus, 'device'));
    byId('userLedToggle').addEventListener('click', toggleUserLed);
    byId('c5BatteryInfoPanel').addEventListener('toggle', () => {
      if (byId('c5BatteryInfoPanel').open && authToken &&
          byId('batteryStatus').textContent.startsWith('Open this section'))
        withBusy(loadBatteryStatus, 'device');
    });
    byId('serialSettingsForm').addEventListener('submit', event => {
      event.preventDefault();
      withBusy(saveSerialSettings, 'serial');
    });
    byId('mcpSettingsForm').addEventListener('submit', event => {
      event.preventDefault();
      withBusy(saveMcpSettings, 'mcp');
    });
    byId('mcpBearerKeyRotate').addEventListener('click', () => withBusy(rotateMcpKey, 'mcp'));
    byId('mcpBearerKeyToggle').addEventListener('click', () => {
      const field = byId('mcpBearerKey');
      const show = field.type === 'password';
      field.type = show ? 'text' : 'password';
      byId('mcpBearerKeyToggle').textContent = show ? 'Hide' : 'Show';
    });
    byId('mcpBearerKeyCopy').addEventListener('click', copyMcpKey);
    byId('serialSessionTokenToggle').addEventListener('click', () => {
      const field = byId('serialSessionToken');
      const show = field.type === 'password';
      field.type = show ? 'text' : 'password';
      byId('serialSessionTokenToggle').textContent = show ? 'Hide' : 'Show';
    });
    byId('serialSessionTokenCopy').addEventListener('click', copySerialSessionToken);
    byId('stm32ConsoleRefresh').addEventListener('click', refreshSerialConsolePreview);
    byId('sdFilesBusyDialog').addEventListener('cancel', event => event.preventDefault());
    byId('sdFilesPanel').addEventListener('toggle', () => {
      if (byId('sdFilesPanel').open && authToken && !sdFilesLoaded)
        withSdBusy(() => loadSdFiles(false), 'Reading NanoVNA-H4 SD card files…');
    });
    byId('sdFilesRefresh').addEventListener('click', () =>
      withSdBusy(() => loadSdFiles(false), 'Reading NanoVNA-H4 SD card files…'));
    byId('sdFilesParent').addEventListener('click', () =>
      withSdBusy(goToSdParent, 'Reading NanoVNA-H4 SD card directory…'));
    byId('sdFilesMore').addEventListener('click', () =>
      withSdBusy(() => loadSdFiles(true), 'Reading more NanoVNA-H4 SD card files…'));
    byId('sdFileInput').addEventListener('change', updateSdControls);
    byId('sdFileUpload').addEventListener('click', () =>
      withSdBusy(uploadSdFile, 'Uploading file to NanoVNA-H4 SD card…'));
    byId('stm32ConsoleClear').addEventListener('click', () => {
      byId('stm32ConsolePreview').textContent = '';
      byId('stm32ConsoleStatus').textContent = 'Preview cleared; new STM32 output will appear here.';
    });
    byId('uartBaudApply').addEventListener('click', () => withBusy(changeUartBaud));
    byId('credentialForm').addEventListener('submit', event => { event.preventDefault(); withBusy(changeCredentials, 'auth'); });
    byId('skipCredentialPrompt').addEventListener('click', () => {
      sessionStorage.setItem('dipstick-default-prompt-dismissed', '1');
      byId('credentialPrompt').close();
      withBusy(connect, 'auth');
    });
    byId('credentialPrompt').addEventListener('cancel', () => {
      sessionStorage.setItem('dipstick-default-prompt-dismissed', '1');
      withBusy(connect, 'auth');
    });
    byId('capabilityRetry').addEventListener('click', () => withBusy(() => loadCapabilities(true), 'device'));
    byId('serialTest').addEventListener('click', () => withBusy(testSerialConnection, 'device'));
    byId('featurePanels').addEventListener('change', event => {
      if (event.target.id === 'bandSelect') updateBandHint();
    });
    const featureActions = {
      scanButton: () => withBusy(() => scanSelected(false)),
      multiScanButton: () => withBusy(() => scanSelected(true)),
      configRefresh: () => withBusy(loadDipstickConfig),
      runDipstickChart: () => withBusy(() => runDipstickChart()),
      tuneButton: () => withBusy(tune),
      calBegin: () => withBusy(() => calibrationAction('begin', Number(byId('calRange').value))),
      calStep: () => withBusy(() => calibrationAction(['open', 'short', 'load'][calibration ? calibration.step : 0])),
      calAbort: () => withBusy(() => calibrationAction('abort')),
      calRefresh: () => withBusy(refreshCalibration),
      cableButton: () => withBusy(measureCable),
      coaxOpen: () => withBusy(() => coax('open')),
      coaxShort: () => withBusy(() => coax('short')),
      saveResult: () => withBusy(saveCurrent),
      refreshResults: () => withBusy(refreshSavedResults),
      compareResults: () => withBusy(compareSaved)
    };
    byId('featurePanels').addEventListener('click', event => {
      const button = event.target.closest('button');
      if (!button) return;
      if (button.dataset.configField) {
        event.preventDefault();
        withBusy(() => saveDipstickConfig(button.dataset.configField));
      } else if (button.dataset.advancedId) {
        event.preventDefault();
        withBusy(() => runAdvancedAction(button.dataset.advancedId));
      } else if (featureActions[button.id]) {
        event.preventDefault();
        featureActions[button.id]();
      }
    });
    byId('runCommand').addEventListener('click', () => withBusy(() => runCommand()));
    byId('versionCommand').addEventListener('click', () => withBusy(() => runCommand('version')));
    byId('frequencyCommand').addEventListener('click', () => withBusy(() => runCommand('frequencies')));
    byId('uploadFirmware').addEventListener('click', () => withBusy(uploadFirmware));
    byId('stm32FlashButton').addEventListener('click', () => withBusy(uploadStm32Firmware));
    byId('stm32Bootloader').addEventListener('click', () => withBusy(() => stm32Action('bootloader')));
    byId('stm32Reset').addEventListener('click', () => withBusy(() => stm32Action('reset')));
    window.addEventListener('resize', redrawCharts);
    renderCompanionNavigation(null);
    observeBitmapTypography();
    window.setInterval(() => {
      if (byId('c5BatteryInfoPanel').open && authToken &&
          deviceStatus && deviceStatus.target === 'esp32c5')
        loadBatteryStatus();
    }, 30000);
    loadDeviceStatus().catch(() => byId('deviceStatus').textContent = 'Device status unavailable');
    if (authToken) withBusy(connect, 'auth');
    else loadSdAppCatalog().catch(error => {
      byId('sdAppCatalogStatus').textContent = `Could not load SD applications: ${error.message}`;
    });
