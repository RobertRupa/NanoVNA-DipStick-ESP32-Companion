import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';

const root = new URL('../', import.meta.url);
const read = path => readFile(new URL(path, root), 'utf8');
const [html, rootHtml, server, service, serviceHeader, mcp, validation] = await Promise.all([
  read('main/webgui.html'), read('webgui.html'), read('main/web_server.c'),
  read('main/dipstick_service.c'), read('main/dipstick_service.h'),
  read('main/mcp_server.c'), read('main/command_validation.c')
]);

for (const source of [html, rootHtml]) {
  for (const diagnostic of ['DTAPI protocol', 'NanoVNA-H4 UART link', 'STM32 reset controls',
                            'STM32 identity', 'STM32 device ID', 'STM32 unique ID'])
    assert.ok(!source.includes(diagnostic), `${diagnostic} must not be displayed`);
  assert.doesNotMatch(source, /sdCardPanel|sd_transfer_v2|sd_files|sd_info|\/api\/v1\/sd\//,
    'WebGUI must not expose SD support');
  assert.ok(source.includes('id="uartBaud"'), 'UART baud setting control must remain available');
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

assert.doesNotMatch(server, /\/api\/v1\/sd\/|\/api\/v1\/stm32\/info|sd_files|sd_info|sd_transfer_v2|stm32_info/,
  'REST routes and capability JSON must omit SD and STM32 identity');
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

console.log('Removed diagnostics and SD integration checks passed.');