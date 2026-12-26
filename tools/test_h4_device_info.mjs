import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';

const root = new URL('../', import.meta.url);
const read = path => readFile(new URL(path, root), 'utf8');
const [html, rootHtml, server, service, serviceHeader, mcp, validation,
       sdTransfer, sdProtocol, sdProtocolHeader] = await Promise.all([
  read('main/webgui.html'), read('webgui.html'), read('main/web_server.c'),
  read('main/dipstick_service.c'), read('main/dipstick_service.h'),
  read('main/mcp_server.c'), read('main/command_validation.c'),
  read('main/sd_file_transfer.c'), read('main/sd_file_protocol.c'),
  read('main/sd_file_protocol.h')
]);

for (const source of [html, rootHtml]) {
  for (const diagnostic of ['DTAPI protocol', 'NanoVNA-H4 UART link', 'STM32 reset controls',
                            'STM32 identity', 'STM32 device ID', 'STM32 unique ID'])
    assert.ok(!source.includes(diagnostic), `${diagnostic} must not be displayed`);
  assert.ok(source.includes('id="sdFilesPanel"'), 'WebGUI must expose the SD card panel');
  assert.ok(source.includes('/api/v1/sd/files'), 'WebGUI must use the authenticated SD listing route');
  assert.ok(source.includes('/api/v1/sd/file'), 'WebGUI must use the authenticated SD file route');
  assert.ok(source.includes('id="uartBaud"'), 'UART baud setting control must remain available');
  assert.match(source, /async function changeUartBaud\(\)[\s\S]*?api\('\/api\/v1\/uart\/baud', 'POST', \{baud, persist: true\}\)/,
    'WebGUI baud changes must be saved across ESP32 restarts');
  assert.ok(source.includes('id="stm32FlashButton"'), 'STM32 flashing must remain available');
  assert.ok(source.includes('id="stm32Bootloader"'), 'STM32 bootloader operation must remain available');
  assert.ok(source.includes('id="serialTest"'), 'NanoVNA-H4 serial test control must remain available');
  assert.ok(source.includes('id="capabilityRetry"'), 'manual NanoVNA-H4 capability refresh control must remain available');
  assert.match(source, /id="capabilityRetry" class="action-button" type="button">Refresh NanoVNA-H4 capabilities/,
    'capability refresh must remain directly available after a successful read');
}

const capabilitiesLoader = html.slice(
  html.indexOf('async function loadCapabilities('),
  html.indexOf('\n    async function connect()', html.indexOf('async function loadCapabilities('))
);
assert.match(html, /async function testSerialConnection\(\)[\s\S]*?h4Api\('\/api\/v1\/command', 'POST', \{command: 'version'\}\)/,
  'serial test must use the existing allow-listed NanoVNA-H4 command route');
assert.match(html, /byId\('serialTest'\)\.addEventListener\('click'/,
  'serial test control must be wired');
assert.match(validation, /strcmp\(command, "version"\) == 0/,
  'serial test must use an allow-listed version command');
for (const load of ['refreshCalibration', 'refreshSavedResults', 'loadDipstickConfig']) {
  assert.ok(capabilitiesLoader.includes(`await ${load}()`),
    `${load} must be awaited so initial NanoVNA-H4 reads do not race for the operation lock`);
}

function functionBody(source, name) {
  const start = source.indexOf(`static esp_err_t ${name}(`);
  assert.notEqual(start, -1, `${name} must exist`);
  const end = source.indexOf('\nstatic esp_err_t ', start + 1);
  return source.slice(start, end === -1 ? source.length : end);
}

assert.match(server, /\.uri = "\/api\/v1\/sd\/files", \.method = HTTP_GET, \.handler = async_h4_handler/,
  'SD listing must use the authenticated serialized NanoVNA-H4 route');
assert.match(server, /\.uri = "\/api\/v1\/sd\/file", \.method = HTTP_GET, \.handler = async_h4_handler/,
  'SD downloads must use the authenticated serialized NanoVNA-H4 route');
assert.match(server, /\.uri = "\/api\/v1\/sd\/file", \.method = HTTP_POST, \.handler = async_h4_handler/,
  'SD uploads must use the authenticated serialized NanoVNA-H4 route');
assert.match(sdTransfer, /uart_bridge_raw_session_acquire\(\)/,
  'SD transfers must hold an exclusive UART session');
assert.match(sdTransfer, /sd_file_protocol_path_valid\(/,
  'SD file paths must be validated before UART requests');
assert.match(sdProtocolHeader, /SD_FILE_OP_PUT_BEGIN/,
  'DTAPI file protocol operations must be defined');
assert.doesNotMatch(service + serviceHeader + mcp + validation,
  /dipstick_service_sd|sd_files|sd_info|sd_transfer_v2|stm32_info|get_stm32_info|dtapi sd|dtapi stm32/,
  'service, MCP, and command validation must omit info-only DTAPI features');
assert.doesNotMatch(functionBody(server, 'status_handler'), /uart_baud|stm32_.*gpio/,
  'public status must not report UART baud or reset GPIO state');
assert.doesNotMatch(functionBody(server, 'board_info_handler'), /uart_(tx|rx)_gpio|uart_baud|stm32_.*gpio/,
  'Board info must not report UART or STM32 reset GPIOs');
assert.match(functionBody(server, 'serial_settings_get_handler'), /uart_baud/,
  'the serial settings API must keep its own current baud value');
assert.match(server, /\{\.uri = "\/api\/v1\/command", \.method = HTTP_POST, \.handler = async_h4_handler,[\s\S]*?\.user_ctx = &async_command_route\}/,
  'serial test command must use the serialized NanoVNA-H4 route');
assert.match(functionBody(server, 'async_h4_handler'), /xSemaphoreTake\(h4_operation_lock, 0\)/,
  'NanoVNA-H4 command route must acquire the shared operation lock');

console.log('SD route, WebGUI, and diagnostic exposure checks passed.');