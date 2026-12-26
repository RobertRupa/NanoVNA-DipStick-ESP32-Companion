import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const html = fs.readFileSync(new URL('../main/webgui.html', import.meta.url), 'utf8');
const inlineScript = html.match(/<script\b[^>]*>([\s\S]*?)<\/script>/i);
assert.ok(inlineScript, 'WebGUI inline script must exist');
new vm.Script(inlineScript[1]);
assert.match(html, /id="detectedCapabilitiesTitle">Detected capabilities<\/h2>/,
             'the detected capability section must keep a fallback title');
assert.match(inlineScript[1], /byId\('detectedCapabilitiesTitle'\)\.textContent\s*=\s*source\s*&&\s*typeof source\.name === 'string'[\s\S]*?source\.name[\s\S]*?'Detected capabilities'/,
             'the capability section title must use the advertised name as text');
const capabilitiesServerSource = fs.readFileSync(new URL('../main/web_server.c', import.meta.url), 'utf8');
const uartBridgeSource = fs.readFileSync(new URL('../main/uart_bridge.c', import.meta.url), 'utf8');
assert.match(uartBridgeSource,
             /bool detect_dtapi_end\s*=\s*strncmp\(command, "dtapi ", 6\)\s*==\s*0;[\s\S]*?uart_response_terminator_feed\(&terminator,\s*\(uint8_t\)ch,\s*detect_dtapi_end\)/,
             'DTAPI replies must complete on their END record even when H4 omits the shell prompt');
const webRouteTable = capabilitiesServerSource.match(
  /const httpd_uri_t routes\[\] = \{([\s\S]*?)\n  \};/);
const wikiServerSource = fs.readFileSync(new URL('../main/wiki_server.c', import.meta.url), 'utf8');
const wikiRouteTable = wikiServerSource.match(
  /const httpd_uri_t routes\[\] = \{([\s\S]*?)\n  \};/);
assert.ok(webRouteTable && wikiRouteTable, 'WebGUI and wiki HTTP routes must be declared');
const handlerCapacity = Number(capabilitiesServerSource.match(
  /config\.max_uri_handlers\s*=\s*(\d+)/)?.[1]);
const registeredHandlerCount =
  (webRouteTable[1].match(/\.uri\s*=/g) || []).length +
  (wikiRouteTable[1].match(/\.uri\s*=/g) || []).length;
assert.ok(Number.isInteger(handlerCapacity) &&
          handlerCapacity >= registeredHandlerCount + 16,
          `HTTP handler capacity (${handlerCapacity}) must leave at least 16 slots beyond ${registeredHandlerCount} routes`);
const capabilitiesHandler = capabilitiesServerSource.match(
  /static esp_err_t capabilities_handler\(httpd_req_t \*request\)[\s\S]*?\n}\n/);
assert.ok(capabilitiesHandler, 'the authenticated capabilities API must exist');
assert.match(capabilitiesHandler[0],
             /needs_refresh\s*=\s*capabilities_state\s*==\s*CAPABILITIES_EMPTY\s*;/,
             'polling must return a failed capability state instead of hiding it with an automatic retry');
assert.match(capabilitiesHandler[0],
             /if\s*\(needs_refresh\s*\|\|\s*force_refresh\)\s*schedule_capabilities_refresh\(force_refresh\)/,
             'capability refresh must still be available through an explicit refresh request');
const capabilitiesRefreshTask = capabilitiesServerSource.match(
  /static void capabilities_refresh_task\(void \*context\)[\s\S]*?\n}\n/);
assert.ok(capabilitiesRefreshTask, 'the asynchronous capabilities refresh task must exist');
assert.match(capabilitiesRefreshTask[0],
             /xSemaphoreTake\(h4_operation_lock,\s*pdMS_TO_TICKS\(CAPABILITIES_LOCK_TIMEOUT_MS\)\)/,
             'capability refresh must stop waiting for a busy H4 operation instead of staying loading forever');
assert.match(capabilitiesServerSource, /cJSON_AddStringToObject\(json, "name", caps->name\)/,
             'the capabilities API must expose the name advertised by the STM32');
assert.match(capabilitiesServerSource,
             /cJSON_AddBoolToObject\(features, "sd_files", \(caps->features & DIPSTICK_FEATURE_SD_FILES\) != 0\)/,
             'the capabilities API must expose whether H4 advertised SD file access');
assert.match(capabilitiesServerSource,
             /cJSON_AddBoolToObject\(features, "sd_info", \(caps->features & DIPSTICK_FEATURE_SD_INFO\) != 0\)/,
             'the capabilities API must expose whether H4 advertised SD-card metadata');
assert.match(capabilitiesServerSource,
             /dipstick_service_sd_info\(&info\)[\s\S]*?"filesystem", info\.filesystem/,
             'the SD files API must include card presence and filesystem metadata when available');
const sdFilesHandler = capabilitiesServerSource.match(
  /static esp_err_t sd_files_handler\(httpd_req_t \*request\)[\s\S]*?\n}\n/);
assert.ok(sdFilesHandler, 'the authenticated SD information endpoint must exist');
assert.match(sdFilesHandler[0],
             /files_supported = h4_sd_files_available\(\)[\s\S]*?info_supported = h4_sd_info_available\(\)[\s\S]*?if \(!files_supported && !info_supported\)/,
             'SD device information must remain available when file listing is unsupported');
assert.match(sdFilesHandler[0],
             /files_supported \? dipstick_service_sd_list\(&list\) : DIPSTICK_OK/,
             'the API must not issue an SD list command unless sd_files was advertised');
assert.match(capabilitiesServerSource,
             /capabilities_state == CAPABILITIES_READY[\s\S]*?startup_capabilities_loaded[\s\S]*?DIPSTICK_FEATURE_SD_FILES/,
             'SD access must require a successfully loaded capability report advertising sd_files');
const commandHandler = capabilitiesServerSource.match(
  /static esp_err_t command_handler\(httpd_req_t \*request\)[\s\S]*?\n}\n/);
assert.ok(commandHandler, 'the authenticated H4 command API must exist');
assert.match(commandHandler[0],
             /is_sd_access_command[\s\S]*?h4_sd_files_available[\s\S]*?503 Service Unavailable[\s\S]*?uart_bridge_command/,
             'SD commands must be blocked before UART access unless capabilities confirm support');
assert.match(commandHandler[0],
             /is_sd_info_command[\s\S]*?h4_sd_info_available/,
             'the SD-info command must additionally require its advertised capability');
for (const feature of ['config', 'chart', 'advanced']) {
  assert.match(capabilitiesServerSource, new RegExp(`cJSON_AddBoolToObject\\(features, "${feature}"`),
               `the capabilities API must expose the ${feature} feature`);
  assert.match(html, new RegExp(`id="capability-${feature}"`),
               `the WebGUI must provide a ${feature} feature panel`);
}
assert.match(inlineScript[1], /source\.advanced[\s\S]*?button\.dataset\.advancedId/,
             'the WebGUI must render advertised Advanced actions');
assert.match(inlineScript[1], /dtapi config set \$\{field\} \$\{value\}/,
             'the WebGUI must expose validated DipStick configuration updates');
assert.match(inlineScript[1], /dtapi chart \$\{request\.type\} \$\{request\.start\} \$\{request\.stop\} \$\{request\.points\}/,
             'the WebGUI must run range-validated H4 chart subcommands');
assert.match(inlineScript[1], /dtapi filter \$\{request\.start\} \$\{request\.stop\} \$\{request\.points\}/,
             'the WebGUI must invoke Filter Check as a DTAPI subcommand');
assert.match(inlineScript[1], /runFeatureCommand\('dtapi choke'\)/,
             'the WebGUI must invoke Choke Check as a DTAPI subcommand');
assert.match(html, /\.results-list:not\(\.dipstick-config-table\)[\s\S]*?nth-child\(3\)/,
             'mobile layout must keep the DipStick configuration editor visible');
const commandValidation = fs.readFileSync(new URL('../main/command_validation.c', import.meta.url), 'utf8');
assert.match(commandValidation, /is_config_field[\s\S]*?serial_speed/,
             'configuration writes must be restricted to known H4 fields');
assert.match(commandValidation, /LONG_COMMAND_TIMEOUT_MS/,
             'long-running chart and Advanced measurements must use the extended command timeout');

const header = html.slice(html.indexOf('<header class="top">'), html.indexOf('</header>'));
const deviceStatus = header.indexOf('id="deviceStatus"');
const wifiHeaderStatus = header.indexOf('id="wifiHeaderStatus"');
const wifiStatus = header.indexOf('id="wifiStatus"');
const wifiIpLine = header.indexOf('id="wifiIpLine"');
const themeControl = header.indexOf('id="themeControl"');
assert.ok(deviceStatus >= 0 && wifiHeaderStatus > deviceStatus && wifiStatus > wifiHeaderStatus &&
          wifiIpLine > wifiStatus && themeControl > wifiIpLine,
          'Wi-Fi status and DHCP address must appear between device status and the theme selector');
const wifiPanel = html.slice(html.indexOf('id="wifiPanel"'), html.indexOf('</section>', html.indexOf('id="wifiPanel"')));
assert.ok(!wifiPanel.includes('id="wifiStatus"') && !wifiPanel.includes('id="wifiIpLine"'),
          'Wi-Fi connection status must not remain inside the Wi-Fi settings panel');
const styles = html.match(/<style>([\s\S]*?)<\/style>/i)?.[1] || '';
assert.match(styles, /@media \(max-width: 600px\)[\s\S]*?\.top \{[^}]*flex-direction: column;/,
             'the header sections must stack vertically on narrow screens');
const appContent = html.match(/<main id="appContent"[^>]*>([\s\S]*?)<\/main>/)?.[1];
assert.ok(appContent, 'authenticated app content must exist');
const serialSettingsIndex = appContent.indexOf(
  '<details class="card" aria-labelledby="serialSettingsTitle">');
const serialSettingsTail = appContent.slice(serialSettingsIndex).trimEnd();
let detailsDepth = 0;
let serialSettingsEnd = -1;
for (const match of serialSettingsTail.matchAll(/<\/?details\b[^>]*>/g)) {
  detailsDepth += match[0].startsWith('</') ? -1 : 1;
  if (detailsDepth === 0) {
    serialSettingsEnd = match.index + match[0].length;
    break;
  }
}
assert.ok(serialSettingsIndex >= 0 && serialSettingsEnd === serialSettingsTail.length &&
          serialSettingsTail.endsWith('</details>'),
          'serial console settings must be the final appContent details panel');
assert.match(html, /id="stm32ConsolePreview"/,
             'H4 controls must include the shared STM32 console preview');
assert.match(html, /id="h4DeviceInfo"[\s\S]*?id="h4Stm32Info"[\s\S]*?id="h4SdInfo"/,
             'H4 controls must show STM32 and SD-card device information');
assert.match(inlineScript[1], /function renderH4DeviceInfo\(source, firmwareVersion\)[\s\S]*?source\.protocol[\s\S]*?stm32_control_available/,
             'device info must include the H4 firmware, DTAPI, UART and STM32 control state');
assert.match(inlineScript[1], /function renderSdDeviceInfo\(state, files = \[\], totalBytes = 0, detail = '', cardInfo = null, filesSupported = true\)[\s\S]*?Card detected[\s\S]*?Filesystem[\s\S]*?Listed file sizes[\s\S]*?total card capacity and free space are not exposed/i,
             'SD info must show H4-reported card presence and filesystem without claiming unavailable capacity');
assert.match(inlineScript[1], /const sdInfoAvailable = capabilities\.features\.sd_info === true[\s\S]*?if \(sdFilesAvailable \|\| sdInfoAvailable\)/,
             'the WebGUI must query card info even when the H4 does not support file listing');
assert.match(inlineScript[1], /byId\('h4DeviceInfoRefresh'\)\.addEventListener\('click',[\s\S]*?loadCapabilities\(true\)/,
             'device info refresh must reload H4 capabilities and read-only information');
assert.match(inlineScript[1], /function showCapabilitiesError\([\s\S]*?byId\('sdCardPanel'\)\.classList\.add\('hidden'\)/,
             'stale SD card files must be hidden if the H4 capabilities refresh fails');
assert.match(inlineScript[1], /\/api\/v1\/serial\/settings[\s\S]*?tcp_auth_required/,
             'the WebGUI must load and save all serial console settings');
assert.match(inlineScript[1], /\/api\/v1\/serial\/console\?after=/,
             'the console preview must poll the cursor-based buffer API');
const serialConsoleHandler = capabilitiesServerSource.match(
  /static esp_err_t serial_console_read_handler\(httpd_req_t \*request\)[\s\S]*?\n}\n/);
assert.ok(serialConsoleHandler, 'the authenticated console buffer API must exist');
assert.match(serialConsoleHandler[0], /require_authorization/,
             'the serial console preview API must require authorization');
assert.match(serialConsoleHandler[0], /uart_bridge_console_read/,
             'the serial console preview API must read the shared buffer');
assert.doesNotMatch(serialConsoleHandler[0], /uart_read_bytes|uart_write_bytes|uart_flush_input/,
                    'HTTP must not access the STM32 UART directly');

const bootloader = fs.readFileSync(new URL('../main/stm32_bootloader.c', import.meta.url), 'utf8');
const flashSizeKconfig = fs.readFileSync(new URL('../main/Kconfig.projbuild', import.meta.url), 'utf8');
assert.match(flashSizeKconfig, /config DIPSTICK_STM32_FLASH_SIZE_KB[\s\S]*?range 0 256[\s\S]*?default 0/,
             'STM32 flash-size override must support auto-detection by default');
const flashSizeDefaults = fs.readFileSync(new URL('../sdkconfig.defaults', import.meta.url), 'utf8');
assert.match(flashSizeDefaults, /^CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB=256$/m,
             'the confirmed test H4 must use its 256 KiB flash map');
assert.match(bootloader, /CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB/,
             'STM32 flash validation must support a configured flash-size override');
assert.match(bootloader, /configured flash size.*%u KiB/i,
             'STM32 flash-size overrides must be logged explicitly');
assert.match(bootloader, /STM32 ROM reports %u KiB flash/,
             'STM32 update diagnostics must report the flash size read from ROM');
assert.match(bootloader, /STM32 image segment %u.*exceeds application limit 0x%08x/,
             'out-of-range STM32 image segments must log their address range and flash limit');
assert.match(bootloader, /STM32 application vectors invalid: stack=0x%08x reset=0x%08x/,
             'invalid STM32 reset vectors must be distinguishable from flash-size failures');
assert.match(bootloader, /report_bootloader_error\("ROM bootloader synchronization", err\)/,
             'STM32 synchronization timeouts must identify the failed stage');
assert.match(bootloader, /report_bootloader_error\("GET command list", err\)/,
             'STM32 GET command-list timeouts must identify the failed stage');
assert.match(bootloader, /report_bootloader_error\("GET device ID", err\)/,
             'STM32 device-ID timeouts must identify the failed stage');
assert.match(bootloader, /report_bootloader_error\("flash-size read", err\)/,
             'STM32 flash-size timeouts must identify the failed stage');
const uartBridge = fs.readFileSync(new URL('../main/uart_bridge.c', import.meta.url), 'utf8');
assert.match(uartBridge, /UART read timed out after %u of %u bytes/,
             'STM32 UART read timeouts must report how many response bytes arrived');
const readMemory = bootloader.match(/static esp_err_t read_memory\([\s\S]*?\n}\n/);
assert.ok(readMemory, 'STM32 Read Memory implementation must exist');
const lengthWrite = readMemory[0].indexOf('uart_bridge_raw_write(length_frame');
const lengthAck = readMemory[0].indexOf('receive_ack(', lengthWrite);
const dataRead = readMemory[0].indexOf('uart_bridge_raw_read(data, length', lengthWrite);
assert.ok(lengthWrite >= 0 && lengthAck > lengthWrite && dataRead > lengthAck,
          'STM32 Read Memory must receive the length ACK before reading data');
const lengthFrame = readMemory[0].match(/uint8_t length_frame\[\] = \{([\s\S]*?)\};/);
assert.ok(lengthFrame && /length\s*-\s*1/.test(lengthFrame[1]) &&
          /~/.test(lengthFrame[1]) &&
          /uart_bridge_raw_write\(length_frame, sizeof\(length_frame\)/.test(readMemory[0]),
          'STM32 Read Memory must send the length byte and its complement checksum');

const control = fs.readFileSync(new URL('../main/stm32_control.c', import.meta.url), 'utf8');
const controlInit = control.match(/esp_err_t stm32_control_init\(void\)[\s\S]*?\n}\n/);
assert.ok(controlInit, 'STM32 control initialization must exist');
assert.ok(controlInit[0].includes('initialize_control_gpios()'),
          'STM32 control pins must be initialized during ESP32 startup');
const boot0Config = control.match(/const gpio_config_t boot0_config = \{[\s\S]*?\n  \};/);
assert.ok(boot0Config && /\.pull_down_en = GPIO_PULLDOWN_ENABLE/.test(boot0Config[0]),
          'STM32 BOOT0 GPIO must enable its internal pull-down');
const reset = control.match(/static esp_err_t reset_stm32\([\s\S]*?\n}\n/);
assert.ok(reset, 'STM32 reset control implementation must exist');
const nrstAssert = reset[0].indexOf('gpio_set_level(nrst_driver_gpio, STM32_NRST_ASSERT_LEVEL)');
const bootModeSelect = reset[0].indexOf('gpio_set_level(boot0_gpio, enter_bootloader ? 1 : 0)');
const nrstRelease = reset[0].indexOf('gpio_set_level(nrst_driver_gpio, STM32_NRST_RELEASE_LEVEL)', nrstAssert);
assert.ok(nrstAssert >= 0 && bootModeSelect > nrstAssert && nrstRelease > bootModeSelect,
          'STM32 boot mode must be selected while NRST is asserted');
assert.match(control, /#if CONFIG_DIPSTICK_STM32_NRST_ACTIVE_LOW[\s\S]*?#define STM32_NRST_ASSERT_LEVEL 0[\s\S]*?#define STM32_NRST_RELEASE_LEVEL 1[\s\S]*?#define STM32_NRST_GPIO_MODE GPIO_MODE_OUTPUT_OD/,
             'direct NRST wiring must assert low and use open-drain mode');
assert.match(control, /#define STM32_NRST_PULLUP GPIO_PULLUP_ENABLE/,
             'direct NRST wiring must enable the ESP32 GPIO pull-up');
const nrstConfig = control.match(/const gpio_config_t nrst_config = \{[\s\S]*?\n  \};/);
assert.ok(nrstConfig && /\.pull_up_en = STM32_NRST_PULLUP/.test(nrstConfig[0]),
          'NRST GPIO configuration must apply the selected pull-up setting');
const resetSuccessPath = reset[0].slice(
  reset[0].indexOf('esp_err_t err = initialize_control_gpios();'),
  reset[0].indexOf('\n  if (err != ESP_OK) {')
);
const pulseAssert = resetSuccessPath.indexOf('gpio_set_level(nrst_driver_gpio, STM32_NRST_ASSERT_LEVEL)');
const pulseBootMode = resetSuccessPath.indexOf('gpio_set_level(boot0_gpio, enter_bootloader ? 1 : 0)', pulseAssert);
const pulseDelay = resetSuccessPath.indexOf('vTaskDelay(pdMS_TO_TICKS(100))', pulseBootMode);
const pulseRelease = resetSuccessPath.indexOf('gpio_set_level(nrst_driver_gpio, STM32_NRST_RELEASE_LEVEL)', pulseDelay);
assert.ok(pulseAssert >= 0 && pulseBootMode > pulseAssert && pulseDelay > pulseBootMode &&
          pulseRelease > pulseDelay,
          'STM32 NRST must be released after being held low for about 100 ms');
const boot0LowAfterRelease = resetSuccessPath.indexOf('gpio_set_level(boot0_gpio, 0)', pulseRelease);
assert.equal(boot0LowAfterRelease, -1,
             'STM32 BOOT0 must remain asserted after reset until the bootloader operation explicitly resets to application');

const kconfig = fs.readFileSync(new URL('../main/Kconfig.projbuild', import.meta.url), 'utf8');
assert.match(kconfig, /config DIPSTICK_UART_BAUD[\s\S]*?default 115200/,
             'fresh configurations must default the H4 UART to 115200 baud');
assert.match(kconfig, /config DIPSTICK_STM32_NRST_ACTIVE_LOW[\s\S]*?default y/,
             'fresh configurations must default direct STM32 NRST wiring to active-low');
assert.match(kconfig, /config DIPSTICK_STM32_NRST_GPIO[\s\S]*?default 24 if IDF_TARGET_ESP32C5/,
             'XIAO ESP32-C5 D5 must be used for STM32 NRST');

const webServer = fs.readFileSync(new URL('../main/web_server.c', import.meta.url), 'utf8');
const updateTask = webServer.match(/static void stm32_update_task\(void \*context\)[\s\S]*?\n}\n/);
assert.ok(updateTask, 'STM32 firmware update task must exist');
const updateHandler = webServer.match(/static esp_err_t stm32_firmware_handler\(httpd_req_t \*request\)[\s\S]*?\n}\n/);
assert.ok(updateHandler, 'STM32 firmware update handler must exist');
const defaults = fs.readFileSync(new URL('../sdkconfig.defaults', import.meta.url), 'utf8');
assert.match(defaults, /^CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y$/m,
             'fresh builds must route the ESP-IDF console to native USB Serial/JTAG');
assert.match(updateHandler[0], /if \(!require_authorization\(request\)\)\s*\{\s*ESP_LOGW\(TAG, "STM32 firmware update request rejected: unauthorized"\);/,
             'STM32 update authorization rejections must be logged before returning');
assert.match(updateTask[0], /ESP_LOGI\(TAG, "Starting STM32 firmware update/,
             'STM32 update task must log its start to the ESP console');
assert.match(updateTask[0], /ESP_LOGE\(TAG, "STM32 firmware update failed: %s"/,
             'STM32 update task must log failures to the ESP console');
const enterBootloader = updateTask[0].indexOf('stm32_control_enter_bootloader()');
const configureBootloaderUart = updateTask[0].indexOf('uart_bridge_bootloader_begin()');
const programFirmware = updateTask[0].indexOf('stm32_bootloader_program(');
assert.ok(enterBootloader >= 0 && configureBootloaderUart > enterBootloader &&
          programFirmware > configureBootloaderUart,
          'STM32 must enter ROM before the host switches UART mode and starts programming');

const parserStart = html.indexOf('    function dfuSeCrc32(');
const parserEnd = html.indexOf('    async function uploadStm32Firmware(', parserStart);
assert.ok(parserStart >= 0 && parserEnd > parserStart,
          'DfuSe parser and image preparation functions must exist');

const context = {
  STM32_MAX_IMAGE_SIZE: 248 * 1024,
  STM32_FLASH_BASE: 0x08000000,
  STM32_MAX_SEGMENTS: 4,
  STM32_MAX_DFUSE_SIZE: 248 * 1024 + 11 + 274 + 4 * 8 + 16,
  Blob,
  DataView,
  Error,
  Number,
  String,
  Uint8Array
};
vm.createContext(context);
vm.runInContext(`${html.slice(parserStart, parserEnd)}
  globalThis.parseDfuSeImage = parseDfuSeImage;
  globalThis.prepareStm32Image = prepareStm32Image;`, context);

function dfuCrc32(bytes) {
  let crc = 0xffffffff;
  for (const byte of bytes) {
    crc ^= byte;
    for (let bit = 0; bit < 8; bit++)
      crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
  }
  return crc >>> 0;
}

function createDfuSe(elements) {
  const prefix = Buffer.alloc(11);
  prefix.write('DfuSe');
  prefix[5] = 1;
  prefix[10] = 1;

  const target = Buffer.alloc(274);
  target.write('Target');
  target[6] = 0;
  target.writeUInt32LE(1, 7);
  target.write('NanoVNA-H4', 11);
  target.writeUInt32LE(elements.reduce((total, element) => total + 8 + element.data.length, 0), 266);
  target.writeUInt32LE(elements.length, 270);

  const elementData = elements.map(element => {
    const header = Buffer.alloc(8);
    header.writeUInt32LE(element.address, 0);
    header.writeUInt32LE(element.data.length, 4);
    return Buffer.concat([header, element.data]);
  });
  const suffix = Buffer.alloc(16);
  suffix.writeUInt16LE(0xdf11, 2);
  suffix.writeUInt16LE(0x0483, 4);
  suffix.writeUInt16LE(0x011a, 6);
  suffix.write('UFD', 8);
  suffix[11] = 16;

  const image = Buffer.concat([prefix, target, ...elementData, suffix]);
  image.writeUInt32LE(image.length - 16, 6);
  image.writeUInt32LE(dfuCrc32(image.subarray(0, image.length - 4)), image.length - 4);
  return image;
}

const app = Buffer.alloc(16, 0xff);
app.writeUInt32LE(0x20000100, 0);
app.writeUInt32LE(0x08000009, 4);
const resource = Buffer.from('H4 resource segment');
const dfu = createDfuSe([
  {address: 0x08000000, data: app},
  {address: 0x08028000, data: resource}
]);

const parsed = context.parseDfuSeImage(new Uint8Array(dfu));
assert.equal(parsed.totalSize, app.length + resource.length);
assert.deepEqual(Array.from(parsed.segments, segment => [segment.address, segment.size]), [
  [0x08000000, app.length],
  [0x08028000, resource.length]
]);

const file = new Blob([dfu]);
Object.defineProperty(file, 'name', {value: 'test.dfu'});
const upload = await context.prepareStm32Image(file);
assert.equal(upload.format, 'sparse-v1');
assert.equal(upload.imageSize, app.length + resource.length);
const envelope = new Uint8Array(await upload.body.arrayBuffer());
assert.equal(String.fromCharCode(...envelope.subarray(0, 4)), 'H4FW');
assert.deepEqual(Array.from(envelope.subarray(0, 8)), [0x48, 0x34, 0x46, 0x57, 1, 2, 0, 0]);
const envelopeView = new DataView(envelope.buffer, envelope.byteOffset, envelope.byteLength);
assert.equal(envelopeView.getUint32(8, true), 0x08000000);
assert.equal(envelopeView.getUint32(12, true), app.length);
assert.equal(envelopeView.getUint32(16, true), 0x08028000);
assert.equal(envelopeView.getUint32(20, true), resource.length);
assert.deepEqual(Buffer.from(envelope.subarray(24)), Buffer.concat([app, resource]));

const corrupted = Buffer.from(dfu);
corrupted[11 + 274 + 8] ^= 1;
assert.throws(() => context.parseDfuSeImage(new Uint8Array(corrupted)), /CRC check failed/);

console.log('DfuSe parser: sparse segments and envelope validated; corrupted CRC rejected.');