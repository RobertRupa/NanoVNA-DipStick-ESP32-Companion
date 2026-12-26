#include "../main/mcp_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../managed_components/espressif__cjson/cJSON/cJSON.h"

typedef struct {
  bool lock_available;
  bool locked;
  bool capabilities_ready;
  uint32_t theme;
  unsigned int command_count;
  char last_command[96];
  dipstick_capabilities_t capabilities;
} fake_h4_t;

static const char capabilities_response[] =
    "DTAPI/1 CAPS\r\n"
    "N,DipStick\r\n"
    "S,0,1,0,7100000,0,0,0,0\r\n"
    "F,scan,tune,calibration,cable,coax,results,config,chart,advanced,loss,filter,choke,sd_files\r\n"
    "B,0,7000000,7200000,0,40m\r\n"
    "M,0,BAND\r\n"
    "R,1,R1\r\n"
    "R,2,R2\r\n"
    "R,3,R3\r\n"
    "A,swr,SWR Chart\r\n"
    "A,loss,Loss Chart\r\n"
    "A,filter,Filter Check\r\n"
    "A,choke,Choke Check\r\n"
    "END\r\n";

static bool fake_try_lock(void *context)
{
  fake_h4_t *fake = context;
  if (!fake->lock_available || fake->locked)
    return false;
  fake->locked = true;
  return true;
}

static void fake_unlock(void *context)
{
  fake_h4_t *fake = context;
  fake->locked = false;
}

static bool fake_get_capabilities(void *context,
                                  dipstick_capabilities_t *capabilities)
{
  fake_h4_t *fake = context;
  if (!fake->capabilities_ready)
    return false;
  *capabilities = fake->capabilities;
  return true;
}

static void fake_set_capabilities(void *context,
                                  const dipstick_capabilities_t *capabilities)
{
  fake_h4_t *fake = context;
  fake->capabilities = *capabilities;
  fake->capabilities_ready = true;
}

static int fake_transport(void *context, const char *command, char *response,
                          size_t response_size, uint32_t timeout_ms)
{
  fake_h4_t *fake = context;
  (void)timeout_ms;
  fake->command_count++;
  snprintf(fake->last_command, sizeof(fake->last_command), "%s", command);
  if (strcmp(command, "dtapi caps") == 0) {
    if (sizeof(capabilities_response) > response_size)
      return DIPSTICK_ERR_OVERFLOW;
    memcpy(response, capabilities_response, sizeof(capabilities_response));
    return DIPSTICK_OK;
  }
  if (strcmp(command, "dtapi config") == 0) {
    int length = snprintf(response, response_size,
                          "DTAPI/1 CONFIG\r\nC,theme,%lu\r\n"
                          "C,brightness,25\r\nEND\r\n",
                          (unsigned long)fake->theme);
    return length < 0 || (size_t)length >= response_size ?
           DIPSTICK_ERR_OVERFLOW : DIPSTICK_OK;
  }
  unsigned int frequency;
  if (sscanf(command, "dtapi tune %u", &frequency) == 1) {
    int length = snprintf(response, response_size,
                          "DTAPI/1 TUNE\r\nT,%u,0,0,150,500,0\r\nEND\r\n",
                          frequency);
    return length < 0 || (size_t)length >= response_size ?
           DIPSTICK_ERR_OVERFLOW : DIPSTICK_OK;
  }
  unsigned int theme;
  if (sscanf(command, "dtapi config set theme %u", &theme) == 1) {
    fake->theme = theme;
    snprintf(response, response_size, "DTAPI/1 OK\r\nEND\r\n");
    return DIPSTICK_OK;
  }
  snprintf(response, response_size, "DTAPI/1 ERR ARG\r\nEND\r\n");
  return DIPSTICK_OK;
}

static cJSON *send_json(const char *body, const char *version,
                        const mcp_server_backend_t *backend,
                        mcp_server_result_t expected_status)
{
  char *response = NULL;
  mcp_server_result_t status = mcp_server_process_json(
      body, strlen(body), version, backend, &response);
  if (status != expected_status) {
    fprintf(stderr, "unexpected MCP process result %d for: %s\n", status,
            body);
    free(response);
    return NULL;
  }
  if (status == MCP_SERVER_NOTIFICATION)
    return NULL;
  if (response == NULL) {
    fprintf(stderr, "missing MCP response for: %s\n", body);
    return NULL;
  }
  cJSON *parsed = cJSON_Parse(response);
  if (parsed == NULL)
    fprintf(stderr, "invalid JSON-RPC response: %s\n", response);
  free(response);
  return parsed;
}

static bool response_is_error(const cJSON *response)
{
  const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
  const cJSON *is_error = cJSON_GetObjectItemCaseSensitive(result, "isError");
  return cJSON_IsTrue(is_error);
}

static cJSON *tool_payload_from_response(const cJSON *response)
{
  const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
  const cJSON *content = cJSON_GetObjectItemCaseSensitive(result, "content");
  const cJSON *first = cJSON_GetArrayItem(content, 0);
  const cJSON *text = cJSON_GetObjectItemCaseSensitive(first, "text");
  return cJSON_IsString(text) ? cJSON_Parse(text->valuestring) : NULL;
}

static bool has_tool(const cJSON *tools, const char *name)
{
  if (!cJSON_IsArray(tools))
    return false;
  for (const cJSON *tool = tools->child; tool != NULL; tool = tool->next) {
    const cJSON *tool_name = cJSON_GetObjectItemCaseSensitive(tool, "name");
    if (cJSON_IsString(tool_name) && strcmp(tool_name->valuestring, name) == 0)
      return true;
  }
  return false;
}

static const cJSON *tools_from_response(const cJSON *response)
{
  const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
  return cJSON_GetObjectItemCaseSensitive(result, "tools");
}

int main(void)
{
  int failures = 0;
  fake_h4_t fake = {.lock_available = true, .theme = 1};
  const mcp_server_backend_t backend = {
    .try_h4_lock = fake_try_lock,
    .unlock_h4 = fake_unlock,
    .get_capabilities = fake_get_capabilities,
    .set_capabilities = fake_set_capabilities,
    .context = &fake,
  };
  dipstick_service_init(fake_transport, &fake, 5000);
  mcp_server_init(&backend);

  cJSON *response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\",\"capabilities\":{},\"clientInfo\":{\"name\":\"host-test\",\"version\":\"1\"}}}",
      NULL, &backend, MCP_SERVER_RESPONSE);
  const cJSON *result = cJSON_GetObjectItemCaseSensitive(response, "result");
  const cJSON *version = cJSON_GetObjectItemCaseSensitive(result,
                                                          "protocolVersion");
  if (!cJSON_IsString(version) ||
      strcmp(version->valuestring, MCP_SERVER_PROTOCOL_VERSION) != 0) {
    fputs("initialize response did not negotiate the supported version\n",
          stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json("{\"jsonrpc\":\"2.0\",\"id\":\"p\",\"method\":\"ping\"}",
                       MCP_SERVER_PROTOCOL_VERSION, &backend,
                       MCP_SERVER_RESPONSE);
  if (response == NULL ||
      cJSON_GetObjectItemCaseSensitive(response, "result") == NULL) {
    fputs("ping did not return a JSON-RPC result\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  char *bad_version_response = NULL;
  if (mcp_server_process_json(
          "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}",
          strlen("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}"),
          "2024-11-05", &backend, &bad_version_response) !=
          MCP_SERVER_BAD_VERSION || bad_version_response != NULL) {
    fputs("unsupported protocol header version was accepted\n", stderr);
    failures++;
  }

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  const cJSON *tools = tools_from_response(response);
  if (!cJSON_IsArray(tools) || cJSON_GetArraySize(tools) != 1 ||
      !has_tool(tools, "get_device_capabilities")) {
    fputs("tools/list did not return only the capabilities tool before discovery\n",
          stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json("{", MCP_SERVER_PROTOCOL_VERSION, &backend,
                       MCP_SERVER_PARSE_ERROR);
  const cJSON *error = cJSON_GetObjectItemCaseSensitive(response, "error");
  const cJSON *error_code = cJSON_GetObjectItemCaseSensitive(error, "code");
  if (!cJSON_IsNumber(error_code) || error_code->valueint != -32700) {
    fputs("malformed JSON did not map to JSON-RPC parse error\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"scan\",\"arguments\":{\"band_id\":0,\"region_id\":1,\"mode_id\":0,\"points\":202}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (!response_is_error(response) || fake.command_count != 0) {
    fputs("invalid scan arguments reached the H4 transport\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"get_device_capabilities\",\"arguments\":{}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (response_is_error(response) || fake.command_count != 1 ||
      strcmp(fake.last_command, "dtapi caps") != 0 || !fake.capabilities_ready) {
    fputs("capabilities tool did not query and cache H4 capabilities\n",
          stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/list\"}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  tools = tools_from_response(response);
  if (!has_tool(tools, "scan") || !has_tool(tools, "tune") ||
      !has_tool(tools, "calibration") || !has_tool(tools, "cable_check") ||
      !has_tool(tools, "coax_test") || !has_tool(tools, "saved_results") ||
      !has_tool(tools, "get_h4_configuration") ||
      !has_tool(tools, "set_h4_configuration") ||
      !has_tool(tools, "sd_files") ||
      !has_tool(tools, "run_advanced")) {
    fputs("tools/list omitted a feature advertised by the H4\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":61,\"method\":\"tools/call\",\"params\":{\"name\":\"sd_files\",\"arguments\":{\"action\":\"read\",\"filename\":\"../secret.txt\"}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (!response_is_error(response) || fake.command_count != 1) {
    fputs("unsafe SD filename reached the H4 transport\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"scan\",\"arguments\":{\"band_id\":1,\"region_id\":1,\"mode_id\":0,\"points\":2}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (!response_is_error(response) || fake.command_count != 1) {
    fputs("scan with an unadvertised band reached the H4 transport\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":62,\"method\":\"tools/call\",\"params\":{\"name\":\"tune\",\"arguments\":{\"frequency_hz\":7100000}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  cJSON *tool_payload = tool_payload_from_response(response);
  const cJSON *frequency = cJSON_GetObjectItemCaseSensitive(tool_payload,
                                                             "frequency_hz");
  if (response_is_error(response) || fake.command_count != 2 ||
      strcmp(fake.last_command, "dtapi tune 7100000") != 0 ||
      !cJSON_IsNumber(frequency) || frequency->valueint != 7100000) {
    fputs("valid tune call did not return typed H4 measurements\n", stderr);
    failures++;
  }
  cJSON_Delete(tool_payload);
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"set_h4_configuration\",\"arguments\":{\"field\":\"theme\",\"value\":7,\"confirm\":true}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (response_is_error(response) || fake.theme != 7 ||
      fake.command_count != 5) {
    fputs("confirmed setting did not use the validated H4 configuration path\n",
          stderr);
    failures++;
  }
  cJSON_Delete(response);

  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":71,\"method\":\"tools/call\",\"params\":{\"name\":\"run_advanced\",\"arguments\":{\"action\":\"choke\"}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (!response_is_error(response) || fake.command_count != 6 ||
      strcmp(fake.last_command, "dtapi choke") != 0) {
    fputs("H4 advanced-action error was not mapped to an MCP tool error\n",
          stderr);
    failures++;
  }
  cJSON_Delete(response);

  unsigned int before_unsupported = fake.command_count;
  fake.capabilities.features &= ~DIPSTICK_FEATURE_SCAN;
  fake_set_capabilities(&fake, &fake.capabilities);
  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"scan\",\"arguments\":{\"band_id\":0,\"region_id\":1,\"mode_id\":0,\"points\":2}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (!response_is_error(response) ||
      fake.command_count != before_unsupported) {
    fputs("unavailable H4 feature was sent to UART\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  fake.lock_available = false;
  response = send_json(
      "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"tune\",\"arguments\":{\"frequency_hz\":7100000}}}",
      MCP_SERVER_PROTOCOL_VERSION, &backend, MCP_SERVER_RESPONSE);
  if (!response_is_error(response) ||
      fake.command_count != before_unsupported) {
    fputs("shared H4 lock contention did not reject the request\n", stderr);
    failures++;
  }
  cJSON_Delete(response);

  return failures == 0 ? 0 : 1;
}