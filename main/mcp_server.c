#include "mcp_server.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "dipstick_service.h"

#ifndef MCP_SERVER_HOST_TEST
#include "esp_http_server.h"
#endif

#define MCP_SERVER_NAME "nanovna-dipstick-companion"
#define MCP_SERVER_VERSION "1.0.0"
#define MCP_H4_CAPABILITIES_TIMEOUT_MS 5000U
#define MCP_H4_RESPONSE_SIZE 16384U

typedef enum {
  MCP_TOOL_GET_CAPABILITIES,
  MCP_TOOL_SCAN,
  MCP_TOOL_TUNE,
  MCP_TOOL_CALIBRATION,
  MCP_TOOL_CABLE_CHECK,
  MCP_TOOL_COAX_TEST,
  MCP_TOOL_SAVED_RESULTS,
  MCP_TOOL_GET_CONFIGURATION,
  MCP_TOOL_SET_CONFIGURATION,
  MCP_TOOL_SD_FILES,
  MCP_TOOL_RUN_ADVANCED,
} mcp_tool_id_t;

typedef struct {
  mcp_tool_id_t id;
  const char *name;
  const char *description;
  const char *input_schema;
  uint32_t feature;
} mcp_tool_definition_t;

static const mcp_tool_definition_t tool_definitions[] = {
  {
    MCP_TOOL_GET_CAPABILITIES,
    "get_device_capabilities",
    "Query the connected NanoVNA-H4/DipStick firmware for its current identity, selected band/mode, calibration state, supported features, bands, regions, modes, and advertised advanced actions. This performs one read-only H4 capabilities query over UART. If this is the first H4 query since boot, call tools/list again afterward to see the newly available feature tools.",
    "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
    0,
  },
  {
    MCP_TOOL_SCAN,
    "scan",
    "Select an advertised band, region, and mode, then run one H4 sweep. Frequencies are integer Hz (50 kHz–3 GHz); points are 2–201. Optional start_hz and stop_hz must be supplied together and must stay within the selected band's advertised limits. This changes the H4 selection and performs a measurement; it does not save a result.",
    "{\"type\":\"object\",\"properties\":{\"band_id\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":31,\"description\":\"Band ID from get_device_capabilities.\"},\"region_id\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":3,\"description\":\"Advertised ITU region ID.\"},\"mode_id\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":7,\"description\":\"Advertised measurement mode ID.\"},\"points\":{\"type\":\"integer\",\"minimum\":2,\"maximum\":201,\"default\":201},\"start_hz\":{\"type\":\"integer\",\"minimum\":50000,\"maximum\":3000000000},\"stop_hz\":{\"type\":\"integer\",\"minimum\":50001,\"maximum\":3000000000}},\"required\":[\"band_id\",\"region_id\",\"mode_id\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_SCAN,
  },
  {
    MCP_TOOL_TUNE,
    "tune",
    "Measure the H4 response at one frequency. frequency_hz is integer Hz from 50 kHz through 3 GHz. This performs a measurement and changes the active H4 frequency; it does not save a result.",
    "{\"type\":\"object\",\"properties\":{\"frequency_hz\":{\"type\":\"integer\",\"minimum\":50000,\"maximum\":3000000000,\"description\":\"Frequency in Hz.\"}},\"required\":[\"frequency_hz\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_TUNE,
  },
  {
    MCP_TOOL_CALIBRATION,
    "calibration",
    "Read or operate the H4 calibration workflow. Actions are status, begin, open, short, load, or abort. begin requires range 0–3; open/short/load require the corresponding standard connected to PORT 1 and advance calibration state. Set confirm=true for every action other than status. Calibration changes device state and calibration data; use status to verify completion.",
    "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"status\",\"begin\",\"open\",\"short\",\"load\",\"abort\"]},\"range\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":3,\"description\":\"Required only for begin.\"},\"confirm\":{\"type\":\"boolean\",\"description\":\"Must be true for begin/open/short/load/abort.\"}},\"required\":[\"action\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_CALIBRATION,
  },
  {
    MCP_TOOL_CABLE_CHECK,
    "cable_check",
    "Run the H4 Cable Check measurement on the attached cable. Connect the cable and keep the measurement setup stable. Returns delay in ps, loss in dB, frequency in Hz, and 12 measurement points. This performs a measurement and does not save a result.",
    "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
    DIPSTICK_FEATURE_CABLE,
  },
  {
    MCP_TOOL_COAX_TEST,
    "coax_test",
    "Run the H4 Coax Test with the far end of the cable open or shorted as specified by action. Take both measurements on the same cable and fixture to estimate impedance, delay, and loss. This performs a measurement and does not save a result.",
    "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"open\",\"short\"]}},\"required\":[\"action\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_COAX,
  },
  {
    MCP_TOOL_SAVED_RESULTS,
    "saved_results",
    "List, read, compare, save, or delete H4 saved sweeps. Sequence IDs are 1–65535. list returns metadata; get returns one SWR curve; compare returns two curves. save and delete require confirm=true and persistently modify H4 result storage; a save requires a current analysis and delete removes the selected stored sequence.",
    "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"list\",\"get\",\"compare\",\"save\",\"delete\"]},\"sequence\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535},\"other_sequence\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535},\"confirm\":{\"type\":\"boolean\",\"description\":\"Must be true for save and delete.\"}},\"required\":[\"action\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_RESULTS,
  },
  {
    MCP_TOOL_GET_CONFIGURATION,
    "get_h4_configuration",
    "Read the H4 configuration fields advertised by its firmware. Values are unsigned integers; returned field names are restricted to the supported DipStick settings. This is read-only.",
    "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
    DIPSTICK_FEATURE_CONFIG,
  },
  {
    MCP_TOOL_SET_CONFIGURATION,
    "set_h4_configuration",
    "Update one H4 setting exposed by its firmware. field must be an advertised supported field and value an integer from 0 through 4294967295; the H4 validates the value and persists it. Requires confirm=true. This changes persistent device configuration; use get_h4_configuration to verify the result.",
    "{\"type\":\"object\",\"properties\":{\"field\":{\"type\":\"string\",\"enum\":[\"theme\",\"brightness\",\"screen\",\"jog\",\"reference\",\"region\",\"generator\",\"connection\",\"serial_speed\"]},\"value\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":4294967295},\"confirm\":{\"type\":\"boolean\",\"const\":true}},\"required\":[\"field\",\"value\",\"confirm\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_CONFIG,
  },
  {
    MCP_TOOL_SD_FILES,
    "sd_files",
    "List H4 SD-card files or read one named file. action=list takes no filename; action=read requires a basename of 1–48 ASCII letters, digits, dot, underscore, or hyphen (not . or ..). This is read-only and can expose file contents; only use it on a trusted device and network. Output is the raw DTAPI/1 text returned by H4.",
    "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"list\",\"read\"]},\"filename\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":48,\"pattern\":\"^[A-Za-z0-9._-]+$\"}},\"required\":[\"action\"],\"additionalProperties\":false}",
    DIPSTICK_FEATURE_SD_FILES,
  },
};

static const char *const configuration_fields[] = {
  "theme", "brightness", "screen", "jog", "reference", "region",
  "generator", "connection", "serial_speed",
};

static const mcp_server_backend_t *active_backend;

static bool add_number(cJSON *object, const char *name, double value)
{
  return cJSON_AddNumberToObject(object, name, value) != NULL;
}

static bool add_string(cJSON *object, const char *name, const char *value)
{
  return cJSON_AddStringToObject(object, name, value) != NULL;
}

static bool add_swr(cJSON *object, const char *name, uint16_t swr100)
{
  if (swr100 == UINT16_MAX)
    return cJSON_AddNullToObject(object, name) != NULL;
  return add_number(object, name, swr100 / 100.0);
}

static bool add_scaled(cJSON *object, const char *name, int32_t value,
                       double scale)
{
  if (value == INT32_MIN + 1)
    return cJSON_AddNullToObject(object, name) != NULL;
  return add_number(object, name, value / scale);
}

static bool add_integer(cJSON *object, const char *name, int32_t value)
{
  if (value == INT32_MIN + 1)
    return cJSON_AddNullToObject(object, name) != NULL;
  return add_number(object, name, value);
}

static bool get_u32(const cJSON *object, const char *name, uint32_t minimum,
                    uint32_t maximum, bool required, uint32_t *value,
                    bool *present)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (present != NULL)
    *present = item != NULL;
  if (item == NULL)
    return !required;
  if (!cJSON_IsNumber(item) || item->valuedouble < (double)minimum ||
      item->valuedouble > (double)maximum ||
      item->valuedouble != (double)(uint64_t)item->valuedouble)
    return false;
  *value = (uint32_t)item->valuedouble;
  return true;
}

static bool get_bool(const cJSON *object, const char *name, bool required,
                     bool *value, bool *present)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (present != NULL)
    *present = item != NULL;
  if (item == NULL)
    return !required;
  if (!cJSON_IsBool(item))
    return false;
  *value = cJSON_IsTrue(item);
  return true;
}

static bool get_enum(const cJSON *object, const char *name,
                     const char *const *values, size_t value_count,
                     bool required, const char **value, bool *present)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (present != NULL)
    *present = item != NULL;
  if (item == NULL)
    return !required;
  if (!cJSON_IsString(item) || item->valuestring == NULL)
    return false;
  for (size_t i = 0; i < value_count; i++) {
    if (strcmp(item->valuestring, values[i]) == 0) {
      *value = values[i];
      return true;
    }
  }
  return false;
}

static bool only_fields(const cJSON *object, const char *const *allowed,
                        size_t allowed_count)
{
  for (const cJSON *item = object->child; item != NULL; item = item->next) {
    for (const cJSON *previous = object->child; previous != item;
         previous = previous->next) {
      if (item->string != NULL && previous->string != NULL &&
          strcmp(item->string, previous->string) == 0)
        return false;
    }
    bool found = false;
    for (size_t i = 0; i < allowed_count; i++) {
      if (item->string != NULL && strcmp(item->string, allowed[i]) == 0) {
        found = true;
        break;
      }
    }
    if (!found)
      return false;
  }
  return true;
}

static bool object_has_duplicate_keys(const cJSON *object)
{
  if (!cJSON_IsObject(object))
    return false;
  for (const cJSON *item = object->child; item != NULL; item = item->next) {
    for (const cJSON *previous = object->child; previous != item;
         previous = previous->next) {
      if (item->string != NULL && previous->string != NULL &&
          strcmp(item->string, previous->string) == 0)
        return true;
    }
  }
  return false;
}

static const mcp_tool_definition_t *find_tool(const char *name)
{
  for (size_t i = 0; i < sizeof(tool_definitions) / sizeof(tool_definitions[0]);
       i++) {
    if (strcmp(name, tool_definitions[i].name) == 0)
      return &tool_definitions[i];
  }
  if (strcmp(name, "run_advanced") == 0) {
    static const mcp_tool_definition_t advanced = {
      MCP_TOOL_RUN_ADVANCED, "run_advanced", "", "", 0
    };
    return &advanced;
  }
  return NULL;
}

static size_t advanced_actions(const dipstick_capabilities_t *capabilities,
                               const char **actions, size_t capacity)
{
  if (capabilities == NULL || actions == NULL)
    return 0;
  size_t count = 0;
  for (size_t i = 0; i < capabilities->advanced_count && count < capacity; i++) {
    const char *id = capabilities->advanced[i].id;
    bool chart_action = (capabilities->features & DIPSTICK_FEATURE_CHART) != 0 &&
        (strcmp(id, "swr") == 0 || strcmp(id, "smith") == 0 ||
         strcmp(id, "rx") == 0 || strcmp(id, "loss") == 0);
    bool advanced_action =
        (capabilities->features & DIPSTICK_FEATURE_ADVANCED) != 0 &&
        (strcmp(id, "filter") == 0 || strcmp(id, "choke") == 0);
    if (chart_action || advanced_action)
      actions[count++] = id;
  }
  return count;
}

static bool advanced_action_available(const dipstick_capabilities_t *caps,
                                      const char *action)
{
  const char *actions[DIPSTICK_MAX_ADVANCED];
  size_t count = advanced_actions(caps, actions,
                                  sizeof(actions) / sizeof(actions[0]));
  for (size_t i = 0; i < count; i++)
    if (strcmp(action, actions[i]) == 0)
      return true;
  return false;
}

static cJSON *advanced_schema(const dipstick_capabilities_t *capabilities)
{
  cJSON *schema = cJSON_Parse(
      "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[]},\"start_hz\":{\"type\":\"integer\",\"minimum\":50000,\"maximum\":3000000000},\"stop_hz\":{\"type\":\"integer\",\"minimum\":50001,\"maximum\":3000000000},\"points\":{\"type\":\"integer\",\"minimum\":2,\"maximum\":201}},\"required\":[\"action\"],\"additionalProperties\":false}");
  if (schema == NULL)
    return NULL;
  cJSON *properties = cJSON_GetObjectItemCaseSensitive(schema, "properties");
  cJSON *action = cJSON_GetObjectItemCaseSensitive(properties, "action");
  cJSON *enum_values = cJSON_GetObjectItemCaseSensitive(action, "enum");
  const char *actions[DIPSTICK_MAX_ADVANCED];
  size_t count = advanced_actions(capabilities, actions,
                                  sizeof(actions) / sizeof(actions[0]));
  for (size_t i = 0; i < count; i++) {
    if (cJSON_AddItemToArray(enum_values, cJSON_CreateString(actions[i])) == 0) {
      cJSON_Delete(schema);
      return NULL;
    }
  }
  return schema;
}

static bool add_tool(cJSON *tools, const mcp_tool_definition_t *definition,
                     const dipstick_capabilities_t *capabilities)
{
  cJSON *tool = cJSON_CreateObject();
  cJSON *schema = definition->id == MCP_TOOL_RUN_ADVANCED ?
                  advanced_schema(capabilities) :
                  cJSON_Parse(definition->input_schema);
  if (tool == NULL || schema == NULL) {
    cJSON_Delete(tool);
    cJSON_Delete(schema);
    return false;
  }
  const char *description = definition->description;
  if (definition->id == MCP_TOOL_RUN_ADVANCED)
    description = "Run only an advanced action advertised by the connected H4 firmware. Chart actions (swr, smith, rx, loss) and Filter Check require start_hz, stop_hz, and points (Hz, 50 kHz–3 GHz, 2–201 points); Choke Check takes only action. H4 validates each allow-listed command; response output is the raw DTAPI/1 text. Measurements do not save results.";
  bool ok = add_string(tool, "name", definition->name) &&
            add_string(tool, "description", description) &&
            cJSON_AddItemToObject(tool, "inputSchema", schema);
  if (!ok) {
    cJSON_Delete(tool);
    cJSON_Delete(schema);
    return false;
  }
  return cJSON_AddItemToArray(tools, tool);
}

static bool tool_is_available(const mcp_tool_definition_t *tool,
                              const dipstick_capabilities_t *capabilities)
{
  if (tool->id == MCP_TOOL_GET_CAPABILITIES)
    return true;
  if (capabilities == NULL)
    return false;
  if (tool->id == MCP_TOOL_RUN_ADVANCED) {
    const char *actions[DIPSTICK_MAX_ADVANCED];
    return advanced_actions(capabilities, actions,
                            sizeof(actions) / sizeof(actions[0])) > 0;
  }
  return (capabilities->features & tool->feature) == tool->feature;
}

static cJSON *make_tools_list(const mcp_server_backend_t *backend)
{
  dipstick_capabilities_t capabilities;
  const dipstick_capabilities_t *available = NULL;
  if (backend != NULL && backend->get_capabilities != NULL &&
      backend->get_capabilities(backend->context, &capabilities))
    available = &capabilities;

  cJSON *result = cJSON_CreateObject();
  cJSON *tools = cJSON_CreateArray();
  if (result == NULL || tools == NULL) {
    cJSON_Delete(result);
    cJSON_Delete(tools);
    return NULL;
  }
  for (size_t i = 0; i < sizeof(tool_definitions) / sizeof(tool_definitions[0]);
       i++) {
    if (tool_is_available(&tool_definitions[i], available) &&
        !add_tool(tools, &tool_definitions[i], available)) {
      cJSON_Delete(result);
      cJSON_Delete(tools);
      return NULL;
    }
  }
  const mcp_tool_definition_t *advanced = find_tool("run_advanced");
  if (tool_is_available(advanced, available) &&
      !add_tool(tools, advanced, available)) {
    cJSON_Delete(result);
    cJSON_Delete(tools);
    return NULL;
  }
  if (!cJSON_AddItemToObject(result, "tools", tools)) {
    cJSON_Delete(result);
    cJSON_Delete(tools);
    return NULL;
  }
  return result;
}

static cJSON *json_rpc_response(const cJSON *id, cJSON *result)
{
  cJSON *response = cJSON_CreateObject();
  cJSON *copied_id = id == NULL ? cJSON_CreateNull() : cJSON_Duplicate(id, 1);
  if (response == NULL || copied_id == NULL || result == NULL) {
    cJSON_Delete(response);
    cJSON_Delete(copied_id);
    cJSON_Delete(result);
    return NULL;
  }
  if (!add_string(response, "jsonrpc", "2.0"))
    goto error;
  if (!cJSON_AddItemToObject(response, "id", copied_id))
    goto error;
  copied_id = NULL;
  if (!cJSON_AddItemToObject(response, "result", result))
    goto error;
  return response;

error:
  cJSON_Delete(response);
  cJSON_Delete(copied_id);
  cJSON_Delete(result);
  return NULL;
}

static cJSON *json_rpc_error(const cJSON *id, int code, const char *message)
{
  cJSON *response = cJSON_CreateObject();
  cJSON *error = cJSON_CreateObject();
  cJSON *copied_id = id == NULL ? cJSON_CreateNull() : cJSON_Duplicate(id, 1);
  if (response == NULL || error == NULL || copied_id == NULL) {
    cJSON_Delete(response);
    cJSON_Delete(error);
    cJSON_Delete(copied_id);
    return NULL;
  }
  if (!add_string(response, "jsonrpc", "2.0"))
    goto error;
  if (!cJSON_AddItemToObject(response, "id", copied_id))
    goto error;
  copied_id = NULL;
  if (!add_number(error, "code", code) ||
      !add_string(error, "message", message) ||
      !cJSON_AddItemToObject(response, "error", error))
    goto error;
  return response;

error:
  cJSON_Delete(response);
  cJSON_Delete(copied_id);
  cJSON_Delete(error);
  return NULL;
}

static char *print_json(cJSON *json)
{
  if (json == NULL)
    return NULL;
  char *text = cJSON_PrintUnformatted(json);
  cJSON_Delete(json);
  return text;
}

static cJSON *tool_result(cJSON *payload, bool is_error)
{
  if (payload == NULL)
    return NULL;
  char *text = cJSON_PrintUnformatted(payload);
  cJSON_Delete(payload);
  if (text == NULL)
    return NULL;
  cJSON *result = cJSON_CreateObject();
  cJSON *content = cJSON_CreateArray();
  cJSON *item = cJSON_CreateObject();
  if (result == NULL || content == NULL || item == NULL ||
      !add_string(item, "type", "text") ||
      !add_string(item, "text", text))
    goto error;
  free(text);
  text = NULL;
  if (!cJSON_AddItemToArray(content, item))
    goto error;
  item = NULL;
  if (!cJSON_AddItemToObject(result, "content", content))
    goto error;
  content = NULL;
  if (cJSON_AddBoolToObject(result, "isError", is_error) == NULL)
    goto error;
  return result;

error:
  free(text);
  cJSON_Delete(result);
  cJSON_Delete(content);
  cJSON_Delete(item);
  return NULL;
}

static cJSON *tool_error(const char *message)
{
  cJSON *payload = cJSON_CreateObject();
  if (payload == NULL || !add_string(payload, "error", message)) {
    cJSON_Delete(payload);
    return NULL;
  }
  return tool_result(payload, true);
}

static const char *service_error_text(int status)
{
  switch (status) {
    case DIPSTICK_ERR_INVALID: return "H4 rejected the request or value.";
    case DIPSTICK_ERR_TIMEOUT: return "NanoVNA-H4 UART operation timed out.";
    case DIPSTICK_ERR_NOT_FOUND: return "The requested saved result was not found.";
    case DIPSTICK_ERR_NO_RESULT: return "There is no current analysis to save.";
    case DIPSTICK_ERR_OVERFLOW: return "The H4 response exceeded the available buffer.";
    case DIPSTICK_ERR_PROTOCOL: return "H4 returned a malformed or unsupported response.";
    default: return "NanoVNA-H4 UART transport failed.";
  }
}

static bool h4_response_rejected(const char *response)
{
  return response != NULL && strncmp(response, "DTAPI/1 ERR", 11U) == 0;
}

static bool add_capabilities(cJSON *payload,
                             const dipstick_capabilities_t *capabilities)
{
  cJSON *bands = cJSON_CreateArray();
  cJSON *modes = cJSON_CreateArray();
  cJSON *regions = cJSON_CreateArray();
  cJSON *features = cJSON_CreateObject();
  cJSON *advanced = cJSON_CreateArray();
  cJSON *selected = cJSON_CreateObject();
  cJSON *calibration = cJSON_CreateObject();
  if (bands == NULL || modes == NULL || regions == NULL || features == NULL ||
      advanced == NULL || selected == NULL || calibration == NULL)
    goto error;
  if (!add_string(payload, "name", capabilities->name) ||
      !add_string(payload, "protocol", "DTAPI/1") ||
      !add_number(selected, "band_id", capabilities->band_id) ||
      !add_number(selected, "region_id", capabilities->region_id) ||
      !add_number(selected, "mode_id", capabilities->mode_id) ||
      !add_number(selected, "target_hz", capabilities->target_hz) ||
      !add_number(calibration, "state", capabilities->calibration_state) ||
      !add_number(calibration, "flags", capabilities->calibration_flags) ||
      !add_number(calibration, "start_hz", capabilities->calibration_start_hz) ||
      !add_number(calibration, "stop_hz", capabilities->calibration_stop_hz))
    goto error;

  for (size_t i = 0; i < capabilities->band_count; i++) {
    const dipstick_band_t *band = &capabilities->bands[i];
    cJSON *item = cJSON_CreateObject();
    if (item == NULL || !add_number(item, "id", band->id) ||
        !add_string(item, "name", band->name) ||
        !add_number(item, "low_hz", band->low_hz) ||
        !add_number(item, "high_hz", band->high_hz) ||
        !add_number(item, "calibration_slot", band->calibration_slot) ||
        !cJSON_AddItemToArray(bands, item)) {
      cJSON_Delete(item);
      goto error;
    }
  }
  for (size_t i = 0; i < capabilities->mode_count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL || !add_number(item, "id", capabilities->modes[i].id) ||
        !add_string(item, "name", capabilities->modes[i].name) ||
        !cJSON_AddItemToArray(modes, item)) {
      cJSON_Delete(item);
      goto error;
    }
  }
  for (size_t i = 0; i < capabilities->region_count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL || !add_number(item, "id", capabilities->regions[i].id) ||
        !add_string(item, "name", capabilities->regions[i].name) ||
        !cJSON_AddItemToArray(regions, item)) {
      cJSON_Delete(item);
      goto error;
    }
  }
  for (size_t i = 0; i < capabilities->advanced_count; i++) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL || !add_string(item, "id", capabilities->advanced[i].id) ||
        !add_string(item, "name", capabilities->advanced[i].name) ||
        !cJSON_AddItemToArray(advanced, item)) {
      cJSON_Delete(item);
      goto error;
    }
  }
  static const struct {
    const char *name;
    uint32_t feature;
  } feature_names[] = {
    {"scan", DIPSTICK_FEATURE_SCAN}, {"tune", DIPSTICK_FEATURE_TUNE},
    {"calibration", DIPSTICK_FEATURE_CALIBRATION},
    {"cable", DIPSTICK_FEATURE_CABLE}, {"coax", DIPSTICK_FEATURE_COAX},
    {"results", DIPSTICK_FEATURE_RESULTS}, {"config", DIPSTICK_FEATURE_CONFIG},
    {"chart", DIPSTICK_FEATURE_CHART}, {"advanced", DIPSTICK_FEATURE_ADVANCED},
    {"sd_files", DIPSTICK_FEATURE_SD_FILES},
  };
  for (size_t i = 0; i < sizeof(feature_names) / sizeof(feature_names[0]); i++) {
    if (cJSON_AddBoolToObject(features, feature_names[i].name,
                              (capabilities->features & feature_names[i].feature) != 0) == NULL)
      goto error;
  }
  if (!cJSON_AddItemToObject(payload, "selected", selected))
    goto error;
  selected = NULL;
  if (!cJSON_AddItemToObject(payload, "calibration", calibration))
    goto error;
  calibration = NULL;
  if (!cJSON_AddItemToObject(payload, "bands", bands))
    goto error;
  bands = NULL;
  if (!cJSON_AddItemToObject(payload, "modes", modes))
    goto error;
  modes = NULL;
  if (!cJSON_AddItemToObject(payload, "regions", regions))
    goto error;
  regions = NULL;
  if (!cJSON_AddItemToObject(payload, "advanced", advanced))
    goto error;
  advanced = NULL;
  if (!cJSON_AddItemToObject(payload, "features", features))
    goto error;
  features = NULL;
  return true;

error:
  cJSON_Delete(bands);
  cJSON_Delete(modes);
  cJSON_Delete(regions);
  cJSON_Delete(features);
  cJSON_Delete(advanced);
  cJSON_Delete(selected);
  cJSON_Delete(calibration);
  return false;
}

static bool add_scan(cJSON *payload, const dipstick_scan_result_t *scan,
                     uint32_t band_id)
{
  cJSON *analysis = cJSON_CreateObject();
  cJSON *points = cJSON_CreateArray();
  if (analysis == NULL || points == NULL)
    goto error;
  if (!add_number(payload, "band_id", band_id) ||
      !add_number(payload, "flags", scan->flags) ||
      !add_number(payload, "calibration_slot", scan->calibration_slot) ||
      !add_number(payload, "calibration_state", scan->calibration_state) ||
      !add_number(payload, "start_hz", scan->start_hz) ||
      !add_number(payload, "stop_hz", scan->stop_hz) ||
      !add_number(analysis, "flags", scan->analysis.flags) ||
      !add_swr(analysis, "swr", scan->analysis.swr100) ||
      !add_number(analysis, "dip_hz", scan->analysis.dip_hz) ||
      !add_number(analysis, "bandwidth_2to1_low_hz",
                  scan->analysis.bandwidth_low_hz) ||
      !add_number(analysis, "bandwidth_2to1_high_hz",
                  scan->analysis.bandwidth_high_hz) ||
      !add_scaled(analysis, "resistance_ohms",
                  scan->analysis.resistance_tenths, 10.0) ||
      !add_scaled(analysis, "reactance_ohms",
                  scan->analysis.reactance_tenths, 10.0) ||
      !cJSON_AddItemToObject(payload, "analysis", analysis))
    goto error;
  analysis = NULL;
  for (size_t i = 0; i < scan->point_count; i++) {
    const dipstick_sample_t *sample = &scan->points[i];
    cJSON *point = cJSON_CreateObject();
    if (point == NULL || !add_number(point, "index", sample->index) ||
        !add_number(point, "frequency_hz", sample->frequency_hz) ||
        !add_swr(point, "swr", sample->swr100) ||
        !add_scaled(point, "gamma_re", sample->gamma_re_10000, 10000.0) ||
        !add_scaled(point, "gamma_im", sample->gamma_im_10000, 10000.0) ||
        !add_scaled(point, "resistance_ohms", sample->resistance_tenths, 10.0) ||
        !add_scaled(point, "reactance_ohms", sample->reactance_tenths, 10.0) ||
        !cJSON_AddItemToArray(points, point)) {
      cJSON_Delete(point);
      goto error;
    }
  }
  if (!cJSON_AddItemToObject(payload, "points", points))
    goto error;
  points = NULL;
  return true;

error:
  cJSON_Delete(analysis);
  cJSON_Delete(points);
  return false;
}

static bool add_calibration(cJSON *payload,
                            const dipstick_calibration_t *calibration)
{
  return add_number(payload, "flags", calibration->flags) &&
         add_number(payload, "range", calibration->range) &&
         add_number(payload, "step", calibration->step) &&
         add_number(payload, "warning", calibration->warning) &&
         cJSON_AddBoolToObject(payload, "complete",
                               calibration->complete != 0) != NULL &&
         cJSON_AddBoolToObject(payload, "active",
                               calibration->active != 0) != NULL &&
         add_number(payload, "start_hz", calibration->start_hz) &&
         add_number(payload, "stop_hz", calibration->stop_hz);
}

static bool add_saved(cJSON *object, const dipstick_saved_result_t *saved,
                      bool include_curve)
{
  if (!add_number(object, "index", saved->index) ||
      !add_number(object, "sequence", saved->sequence) ||
      !add_number(object, "band_id", saved->band_id) ||
      !add_swr(object, "swr", saved->swr100) ||
      !add_number(object, "dip_hz", saved->dip_hz) ||
      !add_number(object, "start_hz", saved->start_hz) ||
      !add_number(object, "stop_hz", saved->stop_hz))
    return false;
  if (include_curve) {
    cJSON *curve = cJSON_CreateArray();
    if (curve == NULL)
      return false;
    for (size_t i = 0; i < saved->curve_count; i++) {
      cJSON *value = saved->curve[i] == UINT16_MAX ? cJSON_CreateNull() :
                     cJSON_CreateNumber(saved->curve[i] / 100.0);
      if (value == NULL || !cJSON_AddItemToArray(curve, value)) {
        cJSON_Delete(value);
        cJSON_Delete(curve);
        return false;
      }
    }
    if (!cJSON_AddItemToObject(object, "swr_curve", curve)) {
      cJSON_Delete(curve);
      return false;
    }
  }
  return true;
}

static bool config_field_supported(const char *field)
{
  for (size_t i = 0; i < sizeof(configuration_fields) /
                         sizeof(configuration_fields[0]); i++)
    if (strcmp(field, configuration_fields[i]) == 0)
      return true;
  return false;
}

static bool sd_filename_valid(const char *filename)
{
  size_t length = strlen(filename);
  if (length == 0 || length > 48 || strcmp(filename, ".") == 0 ||
      strcmp(filename, "..") == 0)
    return false;
  for (const char *current = filename; *current; current++) {
    if (!((*current >= 'a' && *current <= 'z') ||
          (*current >= 'A' && *current <= 'Z') ||
          (*current >= '0' && *current <= '9') || *current == '.' ||
          *current == '_' || *current == '-'))
      return false;
  }
  return true;
}

static bool add_configuration(cJSON *payload, const char *response,
                               const char *match_field, uint32_t match_value,
                               bool *field_seen, bool *matched)
{
  char *copy = malloc(strlen(response) + 1U);
  cJSON *settings = cJSON_CreateArray();
  if (copy == NULL || settings == NULL) {
    free(copy);
    cJSON_Delete(settings);
    return false;
  }
  strcpy(copy, response);
  char *cursor = copy;
  char *line = strpbrk(cursor, "\r\n");
  if (line == NULL) {
    free(copy);
    cJSON_Delete(settings);
    return false;
  }
  *line++ = '\0';
  if (strcmp(cursor, "DTAPI/1 CONFIG") != 0) {
    free(copy);
    cJSON_Delete(settings);
    return false;
  }
  bool ended = false;
  while (*line != '\0') {
    while (*line == '\r' || *line == '\n')
      line++;
    if (*line == '\0')
      break;
    char *end = strpbrk(line, "\r\n");
    if (end != NULL)
      *end = '\0';
    if (strcmp(line, "END") == 0) {
      ended = true;
      if (end != NULL) {
        while (*++end == '\r' || *end == '\n') {}
        if (*end != '\0') {
          free(copy);
          cJSON_Delete(settings);
          return false;
        }
      }
      break;
    }
    char *first = strchr(line, ',');
    char *second = first == NULL ? NULL : strchr(first + 1, ',');
    if (first == NULL || second == NULL || strchr(second + 1, ',') != NULL) {
      free(copy);
      cJSON_Delete(settings);
      return false;
    }
    *first = '\0';
    *second = '\0';
    const char *field = first + 1;
    const char *value_text = second + 1;
    if (strcmp(line, "C") != 0 || !config_field_supported(field) ||
        *value_text == '\0') {
      free(copy);
      cJSON_Delete(settings);
      return false;
    }
    uint64_t value = 0;
    for (const char *current = value_text; *current; current++) {
      if (*current < '0' || *current > '9' ||
          value > (UINT32_MAX - (uint64_t)(*current - '0')) / 10U) {
        free(copy);
        cJSON_Delete(settings);
        return false;
      }
      value = value * 10U + (uint64_t)(*current - '0');
    }
    for (const cJSON *existing = settings->child; existing != NULL;
         existing = existing->next) {
      const cJSON *existing_name = cJSON_GetObjectItemCaseSensitive(existing,
                                                                     "name");
      if (cJSON_IsString(existing_name) &&
          strcmp(existing_name->valuestring, field) == 0) {
        free(copy);
        cJSON_Delete(settings);
        return false;
      }
    }
    cJSON *entry = cJSON_CreateObject();
    if (entry == NULL || !add_string(entry, "name", field) ||
        !add_number(entry, "value", (double)value) ||
        !cJSON_AddItemToArray(settings, entry)) {
      cJSON_Delete(entry);
      free(copy);
      cJSON_Delete(settings);
      return false;
    }
    if (match_field != NULL && strcmp(field, match_field) == 0) {
      if (field_seen != NULL)
        *field_seen = true;
      if (matched != NULL && value == match_value)
        *matched = true;
    }
    if (end == NULL)
      break;
    line = end + 1;
  }
  free(copy);
  if (!ended || !cJSON_AddItemToObject(payload, "settings", settings)) {
    cJSON_Delete(settings);
    return false;
  }
  return true;
}

static bool tool_arguments_valid(const mcp_tool_definition_t *tool,
                                 const cJSON *arguments,
                                 const dipstick_capabilities_t *capabilities,
                                 const char **message)
{
  static const char *const scan_fields[] = {
    "band_id", "region_id", "mode_id", "points", "start_hz", "stop_hz"
  };
  static const char *const calibration_fields_allowed[] = {
    "action", "range", "confirm"
  };
  static const char *const coax_actions[] = {"open", "short"};
  static const char *const saved_actions[] = {
    "list", "get", "compare", "save", "delete"
  };
  static const char *const saved_fields[] = {
    "action", "sequence", "other_sequence", "confirm"
  };
  static const char *const set_fields[] = {"field", "value", "confirm"};
  static const char *const sd_actions[] = {"list", "read"};
  static const char *const sd_fields[] = {"action", "filename"};
  static const char *const set_field_names[] = {
    "theme", "brightness", "screen", "jog", "reference", "region",
    "generator", "connection", "serial_speed"
  };
  static const char *const advanced_fields[] = {
    "action", "start_hz", "stop_hz", "points"
  };
  uint32_t value;
  bool present_start, present_stop, confirm;
  const char *action;

  if (arguments == NULL || !cJSON_IsObject(arguments)) {
    *message = "arguments must be a JSON object";
    return false;
  }
  switch (tool->id) {
    case MCP_TOOL_GET_CAPABILITIES:
    case MCP_TOOL_CABLE_CHECK:
    case MCP_TOOL_GET_CONFIGURATION:
      if (arguments->child != NULL) {
        *message = "this tool takes no arguments";
        return false;
      }
      return true;
    case MCP_TOOL_SCAN: {
      uint32_t band, region, mode, points = 201, start = 0, stop = 0;
      if (!only_fields(arguments, scan_fields,
                       sizeof(scan_fields) / sizeof(scan_fields[0])) ||
          !get_u32(arguments, "band_id", 0, DIPSTICK_MAX_BANDS - 1U, true,
                   &band, NULL) ||
          !get_u32(arguments, "region_id", 1, DIPSTICK_MAX_REGIONS, true,
                   &region, NULL) ||
          !get_u32(arguments, "mode_id", 0, DIPSTICK_MAX_MODES - 1U, true,
                   &mode, NULL) ||
          !get_u32(arguments, "points", 2, DIPSTICK_MAX_SCAN_POINTS, false,
                   &points, NULL) ||
          !get_u32(arguments, "start_hz", 50000, 3000000000U, false,
                   &start, &present_start) ||
          !get_u32(arguments, "stop_hz", 50001, 3000000000U, false,
                   &stop, &present_stop) || present_start != present_stop ||
          (present_start && stop <= start)) {
        *message = "scan requires valid advertised band_id, region_id, mode_id, optional 2–201 points, and an optional paired frequency range";
        return false;
      }
      if (capabilities != NULL) {
        const dipstick_band_t *selected_band = NULL;
        bool have_region = false, have_mode = false;
        for (size_t i = 0; i < capabilities->band_count; i++) {
          if (capabilities->bands[i].id == band) {
            selected_band = &capabilities->bands[i];
            break;
          }
        }
        for (size_t i = 0; i < capabilities->region_count; i++)
          have_region |= capabilities->regions[i].id == region;
        for (size_t i = 0; i < capabilities->mode_count; i++)
          have_mode |= capabilities->modes[i].id == mode;
        if (selected_band == NULL || !have_region || !have_mode ||
            (present_start &&
             (start < selected_band->low_hz || stop > selected_band->high_hz))) {
          *message = "band_id, region_id, mode_id, or frequency range is not advertised by H4";
          return false;
        }
      }
      return true;
    }
    case MCP_TOOL_TUNE:
      if (arguments->child != NULL &&
          only_fields(arguments, (const char *const[]){"frequency_hz"}, 1) &&
          get_u32(arguments, "frequency_hz", 50000, 3000000000U, true,
                  &value, NULL))
        return true;
      *message = "frequency_hz must be an integer from 50000 to 3000000000 Hz";
      return false;
    case MCP_TOOL_CALIBRATION: {
      static const char *const calibration_actions[] = {
        "status", "begin", "open", "short", "load", "abort"
      };
      uint32_t range = 0;
      bool have_range, have_confirm;
      if (!only_fields(arguments, calibration_fields_allowed,
                       sizeof(calibration_fields_allowed) /
                           sizeof(calibration_fields_allowed[0])) ||
          !get_enum(arguments, "action", calibration_actions,
                    sizeof(calibration_actions) / sizeof(calibration_actions[0]),
                    true, &action, NULL) ||
          !get_u32(arguments, "range", 0, 3, false, &range, &have_range) ||
          !get_bool(arguments, "confirm", false, &confirm, &have_confirm) ||
          (strcmp(action, "begin") == 0 && !have_range) ||
          (strcmp(action, "begin") != 0 && have_range) ||
          (strcmp(action, "status") != 0 && (!have_confirm || !confirm))) {
        *message = "calibration action is invalid; begin requires range 0–3 and every state-changing action requires confirm=true";
        return false;
      }
      return true;
    }
    case MCP_TOOL_COAX_TEST:
      if (only_fields(arguments, (const char *const[]){"action"}, 1) &&
          get_enum(arguments, "action", coax_actions,
                    sizeof(coax_actions) / sizeof(coax_actions[0]), true,
                    &action, NULL))
        return true;
      *message = "action must be open or short";
      return false;
    case MCP_TOOL_SAVED_RESULTS: {
      uint32_t sequence = 0, other_sequence = 0;
      bool have_sequence, have_other, have_confirm;
      if (!only_fields(arguments, saved_fields,
                       sizeof(saved_fields) / sizeof(saved_fields[0])) ||
          !get_enum(arguments, "action", saved_actions,
                    sizeof(saved_actions) / sizeof(saved_actions[0]), true,
                    &action, NULL) ||
          !get_u32(arguments, "sequence", 1, UINT16_MAX, false, &sequence,
                   &have_sequence) ||
          !get_u32(arguments, "other_sequence", 1, UINT16_MAX, false,
                   &other_sequence, &have_other) ||
          !get_bool(arguments, "confirm", false, &confirm, &have_confirm)) {
        *message = "saved_results arguments are invalid";
        return false;
      }
      if ((strcmp(action, "get") == 0 || strcmp(action, "delete") == 0) &&
          !have_sequence) {
        *message = "sequence is required for get and delete";
        return false;
      }
      if (strcmp(action, "compare") == 0 &&
          (!have_sequence || !have_other || sequence == other_sequence)) {
        *message = "compare requires two distinct sequence IDs";
        return false;
      }
      if ((strcmp(action, "save") == 0 || strcmp(action, "delete") == 0) &&
          (!have_confirm || !confirm)) {
        *message = "save and delete require confirm=true";
        return false;
      }
      if ((strcmp(action, "list") == 0 || strcmp(action, "save") == 0) &&
          (have_sequence || have_other)) {
        *message = "list and save do not accept sequence IDs";
        return false;
      }
      if (strcmp(action, "get") == 0 && have_other) {
        *message = "get accepts only sequence";
        return false;
      }
      if (strcmp(action, "delete") == 0 && have_other) {
        *message = "delete accepts only sequence and confirmation";
        return false;
      }
      if (have_confirm && strcmp(action, "save") != 0 &&
          strcmp(action, "delete") != 0) {
        *message = "confirm is only accepted for save and delete";
        return false;
      }
      return true;
    }
    case MCP_TOOL_SET_CONFIGURATION: {
      uint32_t setting_value;
      const char *field;
      if (!only_fields(arguments, set_fields,
                       sizeof(set_fields) / sizeof(set_fields[0])) ||
          !get_enum(arguments, "field", set_field_names,
                    sizeof(set_field_names) / sizeof(set_field_names[0]), true,
                    &field, NULL) ||
          !get_u32(arguments, "value", 0, UINT32_MAX, true, &setting_value,
                   NULL) ||
          !get_bool(arguments, "confirm", true, &confirm, NULL) || !confirm) {
        *message = "field, an unsigned 32-bit value, and confirm=true are required";
        return false;
      }
      return true;
    }
    case MCP_TOOL_SD_FILES: {
      const cJSON *filename = cJSON_GetObjectItemCaseSensitive(arguments,
                                                                "filename");
      if (!only_fields(arguments, sd_fields,
                       sizeof(sd_fields) / sizeof(sd_fields[0])) ||
          !get_enum(arguments, "action", sd_actions, 2, true, &action, NULL) ||
          (strcmp(action, "list") == 0 && filename != NULL) ||
          (strcmp(action, "read") == 0 &&
           (!cJSON_IsString(filename) || filename->valuestring == NULL ||
            !sd_filename_valid(filename->valuestring)))) {
        *message = "SD action must be list without filename or read with a safe 1–48 character basename";
        return false;
      }
      return true;
    }
    case MCP_TOOL_RUN_ADVANCED: {
      uint32_t start = 0, stop = 0, points = 0;
      bool have_start, have_stop, have_points;
      const char *actions[DIPSTICK_MAX_ADVANCED];
      size_t action_count = advanced_actions(capabilities, actions,
                                            sizeof(actions) / sizeof(actions[0]));
      if (!only_fields(arguments, advanced_fields,
                       sizeof(advanced_fields) / sizeof(advanced_fields[0])) ||
          !get_enum(arguments, "action", actions, action_count, true, &action,
                    NULL) ||
          !get_u32(arguments, "start_hz", 50000, 3000000000U, false, &start,
                   &have_start) ||
          !get_u32(arguments, "stop_hz", 50001, 3000000000U, false, &stop,
                   &have_stop) ||
          !get_u32(arguments, "points", 2, DIPSTICK_MAX_SCAN_POINTS, false,
                   &points, &have_points)) {
        *message = "advanced action or arguments are invalid";
        return false;
      }
      bool range_action = strcmp(action, "choke") != 0;
      if (range_action && (!have_start || !have_stop || !have_points ||
                           stop <= start)) {
        *message = "chart and filter actions require a valid paired range and 2–201 points";
        return false;
      }
      if (!range_action && (have_start || have_stop || have_points)) {
        *message = "Choke Check does not accept a frequency range";
        return false;
      }
      return true;
    }
  }
  return false;
}

static cJSON *execute_tool(const mcp_tool_definition_t *tool,
                           const cJSON *arguments,
                           const dipstick_capabilities_t *caps,
                           const mcp_server_backend_t *backend)
{
  cJSON *payload = cJSON_CreateObject();
  if (payload == NULL)
    return NULL;
  int status = DIPSTICK_OK;
  switch (tool->id) {
    case MCP_TOOL_GET_CAPABILITIES: {
      dipstick_capabilities_t *current = malloc(sizeof(*current));
      if (current == NULL) {
        cJSON_Delete(payload);
        return tool_error("Not enough memory to query H4 capabilities.");
      }
      status = dipstick_service_capabilities_timeout(
          current, MCP_H4_CAPABILITIES_TIMEOUT_MS);
      if (status == DIPSTICK_OK && backend->set_capabilities != NULL)
        backend->set_capabilities(backend->context, current);
      if (status == DIPSTICK_OK && !add_capabilities(payload, current))
        status = DIPSTICK_ERR_OVERFLOW;
      free(current);
      break;
    }
    case MCP_TOOL_SCAN: {
      uint32_t band, region, mode, points = 201, start = 0, stop = 0;
      bool have_range = cJSON_GetObjectItemCaseSensitive(arguments, "start_hz") != NULL;
      get_u32(arguments, "band_id", 0, DIPSTICK_MAX_BANDS - 1U, true,
              &band, NULL);
      get_u32(arguments, "region_id", 1, DIPSTICK_MAX_REGIONS, true,
              &region, NULL);
      get_u32(arguments, "mode_id", 0, DIPSTICK_MAX_MODES - 1U, true,
              &mode, NULL);
      get_u32(arguments, "points", 2, DIPSTICK_MAX_SCAN_POINTS, false,
              &points, NULL);
      if (have_range) {
        get_u32(arguments, "start_hz", 50000, 3000000000U, true, &start, NULL);
        get_u32(arguments, "stop_hz", 50001, 3000000000U, true, &stop, NULL);
      }
      dipstick_scan_request_t request = {
        .band_id = (int8_t)band,
        .region_id = (int8_t)region,
        .mode_id = (int8_t)mode,
        .have_range = have_range,
        .start_hz = start,
        .stop_hz = stop,
        .points = (uint16_t)points,
      };
      dipstick_scan_result_t *scan = malloc(sizeof(*scan));
      if (scan == NULL) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_scan(&request, scan);
      if (status == DIPSTICK_OK && !add_scan(payload, scan, band))
        status = DIPSTICK_ERR_OVERFLOW;
      free(scan);
      break;
    }
    case MCP_TOOL_TUNE: {
      uint32_t frequency;
      get_u32(arguments, "frequency_hz", 50000, 3000000000U, true,
              &frequency, NULL);
      dipstick_tune_result_t result;
      status = dipstick_service_tune(frequency, &result);
      if (status == DIPSTICK_OK &&
          (!add_number(payload, "frequency_hz", result.frequency_hz) ||
           !add_number(payload, "calibration_slot", result.calibration_slot) ||
           !add_number(payload, "calibration_state", result.calibration_state) ||
           !add_swr(payload, "swr", result.swr100) ||
           !add_scaled(payload, "resistance_ohms", result.resistance_tenths,
                       10.0) ||
           !add_scaled(payload, "reactance_ohms", result.reactance_tenths,
                       10.0)))
        status = DIPSTICK_ERR_OVERFLOW;
      break;
    }
    case MCP_TOOL_CALIBRATION: {
      const char *action;
      static const char *const actions[] = {
        "status", "begin", "open", "short", "load", "abort"
      };
      uint32_t range = 0;
      get_enum(arguments, "action", actions, sizeof(actions) / sizeof(actions[0]),
               true, &action, NULL);
      get_u32(arguments, "range", 0, 3, false, &range, NULL);
      dipstick_calibration_t calibration;
      status = dipstick_service_calibration(action, (int)range, &calibration);
      if (status == DIPSTICK_OK && !add_calibration(payload, &calibration))
        status = DIPSTICK_ERR_OVERFLOW;
      break;
    }
    case MCP_TOOL_CABLE_CHECK: {
      dipstick_cable_result_t *result = malloc(sizeof(*result));
      cJSON *points = cJSON_CreateArray();
      if (result == NULL || points == NULL) {
        free(result);
        cJSON_Delete(points);
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_cable(result);
      if (status == DIPSTICK_OK &&
          (!add_number(payload, "flags", result->flags) ||
           !add_integer(payload, "delay_ps", result->delay_ps) ||
           !add_number(payload, "low_hz", result->low_hz) ||
           !add_number(payload, "high_hz", result->high_hz) ||
           !add_scaled(payload, "loss_low_db", result->loss_low_hundredths,
                       100.0) ||
           !add_scaled(payload, "loss_high_db", result->loss_high_hundredths,
                       100.0)))
        status = DIPSTICK_ERR_OVERFLOW;
      for (size_t i = 0; status == DIPSTICK_OK && i < result->point_count; i++) {
        cJSON *point = cJSON_CreateObject();
        if (point == NULL ||
            !add_number(point, "frequency_hz", result->points[i].frequency_hz) ||
            !add_scaled(point, "loss_db", result->points[i].loss_hundredths,
                        100.0) || !cJSON_AddItemToArray(points, point)) {
          cJSON_Delete(point);
          status = DIPSTICK_ERR_OVERFLOW;
        }
      }
      if (status == DIPSTICK_OK &&
          !cJSON_AddItemToObject(payload, "points", points))
        status = DIPSTICK_ERR_OVERFLOW;
      if (status != DIPSTICK_OK)
        cJSON_Delete(points);
      free(result);
      break;
    }
    case MCP_TOOL_COAX_TEST: {
      const char *action;
      static const char *const actions[] = {"open", "short"};
      get_enum(arguments, "action", actions, 2, true, &action, NULL);
      dipstick_coax_result_t result;
      status = dipstick_service_coax(action, &result);
      if (status == DIPSTICK_OK) {
        if (!add_number(payload, "flags", result.flags) ||
            !add_number(payload, "low_hz", result.low_hz) ||
            !add_number(payload, "high_hz", result.high_hz) ||
            !add_integer(payload, "delay_ps", result.delay_ps) ||
            !add_scaled(payload, "loss_low_db", result.loss_low_hundredths,
                        100.0) ||
            !add_scaled(payload, "loss_high_db", result.loss_high_hundredths,
                        100.0) ||
            !add_number(payload, "status", result.status) ||
            !add_scaled(payload, "characteristic_impedance_ohms",
                        result.z0_hundredths, 100.0))
          status = DIPSTICK_ERR_OVERFLOW;
      }
      break;
    }
    case MCP_TOOL_SAVED_RESULTS: {
      const char *action;
      static const char *const actions[] = {
        "list", "get", "compare", "save", "delete"
      };
      uint32_t sequence = 0, other_sequence = 0;
      get_enum(arguments, "action", actions, 5, true, &action, NULL);
      get_u32(arguments, "sequence", 1, UINT16_MAX, false, &sequence, NULL);
      get_u32(arguments, "other_sequence", 1, UINT16_MAX, false,
              &other_sequence, NULL);
      dipstick_results_t *results = malloc(sizeof(*results));
      if (results == NULL) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_results(action, (uint16_t)sequence,
                                        (uint16_t)other_sequence, results);
      if (status == DIPSTICK_OK) {
        if (strcmp(action, "save") == 0) {
          if (!add_number(payload, "index", results->affected_index) ||
              !add_number(payload, "sequence", results->affected_sequence))
            status = DIPSTICK_ERR_OVERFLOW;
        } else if (strcmp(action, "delete") == 0) {
          if (!add_number(payload, "deleted_sequence",
                          results->affected_sequence))
            status = DIPSTICK_ERR_OVERFLOW;
        } else {
          cJSON *items = cJSON_CreateArray();
          if (items == NULL)
            status = DIPSTICK_ERR_OVERFLOW;
          for (size_t i = 0; status == DIPSTICK_OK && i < results->count; i++) {
            cJSON *item = cJSON_CreateObject();
            if (item == NULL ||
                !add_saved(item, &results->items[i],
                           results->items[i].curve_loaded) ||
                !cJSON_AddItemToArray(items, item)) {
              cJSON_Delete(item);
              status = DIPSTICK_ERR_OVERFLOW;
            }
          }
          if (status == DIPSTICK_OK &&
              !cJSON_AddItemToObject(payload, "results", items))
            status = DIPSTICK_ERR_OVERFLOW;
          if (status != DIPSTICK_OK)
            cJSON_Delete(items);
        }
      }
      free(results);
      break;
    }
    case MCP_TOOL_GET_CONFIGURATION: {
      char *response = malloc(MCP_H4_RESPONSE_SIZE);
      if (response == NULL) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_command("dtapi config", response,
                                        MCP_H4_RESPONSE_SIZE);
      if (status == DIPSTICK_OK &&
          !add_configuration(payload, response, NULL, 0, NULL, NULL))
        status = DIPSTICK_ERR_PROTOCOL;
      free(response);
      break;
    }
    case MCP_TOOL_SD_FILES: {
      const char *action;
      static const char *const actions[] = {"list", "read"};
      get_enum(arguments, "action", actions, 2, true, &action, NULL);
      const cJSON *filename = cJSON_GetObjectItemCaseSensitive(arguments,
                                                                "filename");
      char command[96];
      if (strcmp(action, "list") == 0)
        snprintf(command, sizeof(command), "dtapi sd list");
      else
        snprintf(command, sizeof(command), "dtapi sd read %s",
                 filename->valuestring);
      char *response = malloc(MCP_H4_RESPONSE_SIZE);
      if (response == NULL) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_command(command, response,
                                        MCP_H4_RESPONSE_SIZE);
      if (status == DIPSTICK_OK && h4_response_rejected(response))
        status = DIPSTICK_ERR_INVALID;
      if (status == DIPSTICK_OK &&
          (!add_string(payload, "action", action) ||
           !add_string(payload, "output", response)))
        status = DIPSTICK_ERR_OVERFLOW;
      free(response);
      break;
    }
    case MCP_TOOL_SET_CONFIGURATION: {
      const char *field;
      uint32_t value;
      const char *field_values[] = {
        "theme", "brightness", "screen", "jog", "reference", "region",
        "generator", "connection", "serial_speed"
      };
      get_enum(arguments, "field", field_values,
               sizeof(field_values) / sizeof(field_values[0]), true, &field,
               NULL);
      get_u32(arguments, "value", 0, UINT32_MAX, true, &value, NULL);
      char command[96];
      snprintf(command, sizeof(command), "dtapi config set %s %lu", field,
               (unsigned long)value);
      char *response = malloc(MCP_H4_RESPONSE_SIZE);
      if (response == NULL) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_command("dtapi config", response,
                                        MCP_H4_RESPONSE_SIZE);
      if (status == DIPSTICK_OK) {
        bool field_seen = false;
        bool ignored_match = false;
        cJSON *current_settings = cJSON_CreateObject();
        if (current_settings == NULL ||
            !add_configuration(current_settings, response, field, 0,
                               &field_seen, &ignored_match))
          status = DIPSTICK_ERR_PROTOCOL;
        cJSON_Delete(current_settings);
        if (status == DIPSTICK_OK && !field_seen)
          status = DIPSTICK_ERR_INVALID;
      }
      if (status == DIPSTICK_OK)
        status = dipstick_service_command(command, response,
                                          MCP_H4_RESPONSE_SIZE);
      if (status == DIPSTICK_OK) {
        bool field_seen = false;
        bool matched = false;
        status = dipstick_service_command("dtapi config", response,
                                          MCP_H4_RESPONSE_SIZE);
        if (status == DIPSTICK_OK &&
            !add_configuration(payload, response, field, value, &field_seen,
                               &matched))
          status = DIPSTICK_ERR_PROTOCOL;
        if (status == DIPSTICK_OK && (!field_seen || !matched))
          status = DIPSTICK_ERR_PROTOCOL;
      }
      free(response);
      break;
    }
    case MCP_TOOL_RUN_ADVANCED: {
      const char *action;
      uint32_t start = 0, stop = 0, points = 0;
      const char *actions[DIPSTICK_MAX_ADVANCED];
      size_t action_count = advanced_actions(caps, actions,
                                            sizeof(actions) / sizeof(actions[0]));
      get_enum(arguments, "action", actions, action_count, true, &action, NULL);
      char command[96];
      if (strcmp(action, "choke") == 0) {
        snprintf(command, sizeof(command), "dtapi choke");
      } else {
        get_u32(arguments, "start_hz", 50000, 3000000000U, true, &start, NULL);
        get_u32(arguments, "stop_hz", 50001, 3000000000U, true, &stop, NULL);
        get_u32(arguments, "points", 2, DIPSTICK_MAX_SCAN_POINTS, true,
                &points, NULL);
        if (strcmp(action, "filter") == 0) {
          snprintf(command, sizeof(command), "dtapi filter %lu %lu %lu",
                   (unsigned long)start, (unsigned long)stop,
                   (unsigned long)points);
        } else {
          snprintf(command, sizeof(command), "dtapi chart %s %lu %lu %lu",
                   action, (unsigned long)start, (unsigned long)stop,
                   (unsigned long)points);
        }
      }
      char *response = malloc(MCP_H4_RESPONSE_SIZE);
      if (response == NULL) {
        status = DIPSTICK_ERR_OVERFLOW;
        break;
      }
      status = dipstick_service_command(command, response,
                                        MCP_H4_RESPONSE_SIZE);
      if (status == DIPSTICK_OK && h4_response_rejected(response))
        status = DIPSTICK_ERR_INVALID;
      if (status == DIPSTICK_OK &&
          (!add_string(payload, "action", action) ||
           !add_string(payload, "output", response)))
        status = DIPSTICK_ERR_OVERFLOW;
      free(response);
      break;
    }
  }

  if (status != DIPSTICK_OK) {
    cJSON_Delete(payload);
    return tool_error(service_error_text(status));
  }
  return tool_result(payload, false);
}

static bool tool_has_cached_feature(const mcp_tool_definition_t *tool,
                                    const cJSON *arguments,
                                    const dipstick_capabilities_t *caps)
{
  if (tool->id == MCP_TOOL_GET_CAPABILITIES)
    return true;
  if (caps == NULL)
    return false;
  if (tool->id == MCP_TOOL_RUN_ADVANCED) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(arguments, "action");
    return cJSON_IsString(item) &&
           advanced_action_available(caps, item->valuestring);
  }
  return (caps->features & tool->feature) == tool->feature;
}

static cJSON *call_tool(const cJSON *params,
                        const mcp_server_backend_t *backend,
                        int *rpc_error_code, const char **rpc_error_message)
{
  const cJSON *name_item = cJSON_GetObjectItemCaseSensitive(params, "name");
  const cJSON *arguments = cJSON_GetObjectItemCaseSensitive(params, "arguments");
  if (!cJSON_IsString(name_item) || name_item->valuestring == NULL ||
      (arguments != NULL && !cJSON_IsObject(arguments))) {
    *rpc_error_code = -32602;
    *rpc_error_message = "tools/call requires a tool name and an object of arguments";
    return NULL;
  }
  cJSON *empty_arguments = NULL;
  if (arguments == NULL) {
    empty_arguments = cJSON_CreateObject();
    if (empty_arguments == NULL)
      return NULL;
    arguments = empty_arguments;
  }
  const mcp_tool_definition_t *tool = find_tool(name_item->valuestring);
  if (tool == NULL) {
    cJSON_Delete(empty_arguments);
    return tool_error("Unknown MCP tool.");
  }
  dipstick_capabilities_t capabilities;
  bool have_capabilities = backend != NULL &&
      backend->get_capabilities != NULL &&
      backend->get_capabilities(backend->context, &capabilities);
  const char *validation_message = "invalid tool arguments";
  if (!tool_arguments_valid(tool, arguments,
                            have_capabilities ? &capabilities : NULL,
                            &validation_message)) {
    cJSON_Delete(empty_arguments);
    return tool_error(validation_message);
  }
  if (!tool_has_cached_feature(tool, arguments,
                               have_capabilities ? &capabilities : NULL)) {
    cJSON_Delete(empty_arguments);
    return tool_error("H4 capabilities are not loaded or do not advertise this feature. Call get_device_capabilities first; unavailable H4 functions are not sent over UART.");
  }
  if (backend == NULL || backend->try_h4_lock == NULL ||
      backend->unlock_h4 == NULL ||
      !backend->try_h4_lock(backend->context)) {
    cJSON_Delete(empty_arguments);
    return tool_error("Another NanoVNA-H4 operation is in progress; retry later.");
  }
  cJSON *result = execute_tool(tool, arguments,
                               have_capabilities ? &capabilities : NULL,
                               backend);
  backend->unlock_h4(backend->context);
  cJSON_Delete(empty_arguments);
  if (result == NULL)
    return tool_error("Not enough memory to complete the MCP tool call.");
  return result;
}

void mcp_server_init(const mcp_server_backend_t *backend)
{
  active_backend = backend;
}

static bool protocol_header_valid(const char *method,
                                  const char *protocol_version)
{
  if (strcmp(method, "initialize") == 0)
    return protocol_version == NULL ||
           strcmp(protocol_version, MCP_SERVER_PROTOCOL_VERSION) == 0;
  return protocol_version != NULL &&
         strcmp(protocol_version, MCP_SERVER_PROTOCOL_VERSION) == 0;
}

static cJSON *initialize_result(const cJSON *params, int *error_code,
                                const char **error_message)
{
  const cJSON *version = cJSON_GetObjectItemCaseSensitive(params,
                                                           "protocolVersion");
  const cJSON *capabilities = cJSON_GetObjectItemCaseSensitive(params,
                                                                "capabilities");
  const cJSON *client_info = cJSON_GetObjectItemCaseSensitive(params,
                                                               "clientInfo");
  const cJSON *client_name = cJSON_GetObjectItemCaseSensitive(client_info,
                                                               "name");
  const cJSON *client_version = cJSON_GetObjectItemCaseSensitive(client_info,
                                                                  "version");
  if (!cJSON_IsString(version) ||
      strcmp(version->valuestring, MCP_SERVER_PROTOCOL_VERSION) != 0 ||
      !cJSON_IsObject(capabilities) || !cJSON_IsObject(client_info) ||
      !cJSON_IsString(client_name) || !cJSON_IsString(client_version)) {
    *error_code = -32602;
    *error_message = "initialize requires the supported protocolVersion, clientInfo, and capabilities";
    return NULL;
  }
  cJSON *result = cJSON_CreateObject();
  cJSON *server_info = cJSON_CreateObject();
  cJSON *server_capabilities = cJSON_CreateObject();
  cJSON *tools = cJSON_CreateObject();
  if (result == NULL || server_info == NULL || server_capabilities == NULL ||
      tools == NULL) {
    cJSON_Delete(result);
    cJSON_Delete(server_info);
    cJSON_Delete(server_capabilities);
    cJSON_Delete(tools);
    return NULL;
  }
  if (!add_string(result, "protocolVersion", MCP_SERVER_PROTOCOL_VERSION) ||
      !add_string(server_info, "name", MCP_SERVER_NAME) ||
      !add_string(server_info, "version", MCP_SERVER_VERSION) ||
      cJSON_AddBoolToObject(tools, "listChanged", false) == NULL)
    goto error;
  if (!cJSON_AddItemToObject(server_capabilities, "tools", tools))
    goto error;
  tools = NULL;
  if (!cJSON_AddItemToObject(result, "serverInfo", server_info))
    goto error;
  server_info = NULL;
  if (!cJSON_AddItemToObject(result, "capabilities", server_capabilities))
    goto error;
  server_capabilities = NULL;
  if (!add_string(result, "instructions",
                  "Use get_device_capabilities to read current H4 capabilities. Tool availability reflects the capabilities last reported by H4; measurement and configuration tools use typed arguments and never expose an unrestricted UART command."))
    goto error;
  return result;

error:
  cJSON_Delete(result);
  cJSON_Delete(server_info);
  cJSON_Delete(server_capabilities);
  cJSON_Delete(tools);
  return NULL;
}

static char *encode_rpc_error(const cJSON *id, int code, const char *message)
{
  return print_json(json_rpc_error(id, code, message));
}

static bool valid_rpc_id(const cJSON *id)
{
  return id != NULL && (cJSON_IsString(id) || cJSON_IsNumber(id));
}

mcp_server_result_t mcp_server_process_json(
    const char *body, size_t body_length, const char *protocol_version,
    const mcp_server_backend_t *backend, char **response)
{
  if (response == NULL)
    return MCP_SERVER_PARSE_ERROR;
  *response = NULL;
  if (body == NULL || body_length == 0 ||
      body_length > MCP_SERVER_MAX_BODY_SIZE) {
    *response = encode_rpc_error(NULL, -32700, "Parse error");
    return MCP_SERVER_PARSE_ERROR;
  }
  const char *parse_end = NULL;
  cJSON *request = cJSON_ParseWithLengthOpts(body, body_length, &parse_end,
                                             false);
  if (request == NULL) {
    *response = encode_rpc_error(NULL, -32700, "Parse error");
    return MCP_SERVER_PARSE_ERROR;
  }
  while (parse_end < body + body_length &&
         (*parse_end == ' ' || *parse_end == '\t' || *parse_end == '\r' ||
          *parse_end == '\n'))
    parse_end++;
  if (parse_end != body + body_length || !cJSON_IsObject(request)) {
    *response = encode_rpc_error(NULL, -32600, "Invalid Request");
    cJSON_Delete(request);
    return MCP_SERVER_RESPONSE;
  }
  const cJSON *jsonrpc = cJSON_GetObjectItemCaseSensitive(request, "jsonrpc");
  const cJSON *method = cJSON_GetObjectItemCaseSensitive(request, "method");
  const cJSON *id = cJSON_GetObjectItemCaseSensitive(request, "id");
  const cJSON *params = cJSON_GetObjectItemCaseSensitive(request, "params");
  if (!cJSON_IsString(jsonrpc) || strcmp(jsonrpc->valuestring, "2.0") != 0 ||
      !cJSON_IsString(method) || method->valuestring == NULL ||
      (id != NULL && !valid_rpc_id(id)) ||
      (params != NULL &&
       (!cJSON_IsObject(params) || object_has_duplicate_keys(params))) ||
      object_has_duplicate_keys(request)) {
    *response = encode_rpc_error(id != NULL && valid_rpc_id(id) ? id : NULL,
                                 -32600, "Invalid Request");
    cJSON_Delete(request);
    return MCP_SERVER_RESPONSE;
  }
  const char *method_name = method->valuestring;
  bool notification = id == NULL;
  if (!protocol_header_valid(method_name, protocol_version)) {
    cJSON_Delete(request);
    return MCP_SERVER_BAD_VERSION;
  }
  if (notification) {
    bool initialized_notification =
        strcmp(method_name, "notifications/initialized") == 0;
    cJSON_Delete(request);
    return initialized_notification ? MCP_SERVER_NOTIFICATION :
                                      MCP_SERVER_UNSUPPORTED_NOTIFICATION;
  }

  cJSON *result = NULL;
  int error_code = -32602;
  const char *error_message = "Invalid params";
  if (strcmp(method_name, "initialize") == 0) {
    if (params == NULL) {
      *response = encode_rpc_error(id, error_code, error_message);
    } else {
      result = initialize_result(params, &error_code, &error_message);
      *response = result == NULL ? encode_rpc_error(id, error_code,
                                                    error_message) :
                   print_json(json_rpc_response(id, result));
    }
  } else if (strcmp(method_name, "ping") == 0) {
    result = cJSON_CreateObject();
    *response = print_json(json_rpc_response(id, result));
  } else if (strcmp(method_name, "tools/list") == 0) {
    result = make_tools_list(backend);
    *response = result == NULL ? NULL :
                 print_json(json_rpc_response(id, result));
  } else if (strcmp(method_name, "tools/call") == 0) {
    if (params == NULL) {
      *response = encode_rpc_error(id, error_code,
                                   "tools/call params must be an object");
    } else {
      result = call_tool(params, backend, &error_code, &error_message);
      if (result == NULL && error_code != -32602)
        *response = NULL;
      else if (result == NULL)
        *response = encode_rpc_error(id, error_code, error_message);
      else
        *response = print_json(json_rpc_response(id, result));
    }
  } else {
    *response = encode_rpc_error(id, -32601, "Method not found");
  }
  cJSON_Delete(request);
  return MCP_SERVER_RESPONSE;
}

#ifndef MCP_SERVER_HOST_TEST
static esp_err_t send_mcp_error(httpd_req_t *request, const char *status,
                                const char *message)
{
  httpd_resp_set_status(request, status);
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, message);
}

esp_err_t mcp_server_handle_http(httpd_req_t *request)
{
  if (request->content_len == 0 ||
      request->content_len > MCP_SERVER_MAX_BODY_SIZE)
    return send_mcp_error(request, "413 Payload Too Large",
                          "{\"error\":\"invalid MCP request size\"}");
  char *body = malloc(request->content_len + 1U);
  if (body == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "out of memory");
  size_t received = 0;
  while (received < request->content_len) {
    int count = httpd_req_recv(request, body + received,
                               request->content_len - received);
    if (count <= 0) {
      free(body);
      return send_mcp_error(request, "400 Bad Request",
                            "{\"error\":\"could not read MCP request body\"}");
    }
    received += (size_t)count;
  }
  body[received] = '\0';
  char protocol_version[24];
  const char *version_header = NULL;
  size_t version_length = httpd_req_get_hdr_value_len(request,
                                                       "MCP-Protocol-Version");
  if (version_length > 0) {
    if (version_length >= sizeof(protocol_version) ||
        httpd_req_get_hdr_value_str(request, "MCP-Protocol-Version",
                                    protocol_version,
                                    sizeof(protocol_version)) != ESP_OK) {
      free(body);
      return send_mcp_error(request, "400 Bad Request",
                            "{\"error\":\"invalid MCP-Protocol-Version header\"}");
    }
    version_header = protocol_version;
  }
  char *response = NULL;
  mcp_server_result_t result = mcp_server_process_json(
      body, received, version_header, active_backend, &response);
  free(body);
  if (result == MCP_SERVER_BAD_VERSION) {
    free(response);
    return send_mcp_error(request, "400 Bad Request",
                          "{\"error\":\"missing or unsupported MCP protocol version\"}");
  }
  if (result == MCP_SERVER_UNSUPPORTED_NOTIFICATION) {
    free(response);
    return send_mcp_error(request, "400 Bad Request",
                          "{\"error\":\"unsupported MCP notification\"}");
  }
  if (result == MCP_SERVER_NOTIFICATION) {
    httpd_resp_set_status(request, "202 Accepted");
    httpd_resp_set_hdr(request, "MCP-Protocol-Version",
                       MCP_SERVER_PROTOCOL_VERSION);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, NULL, 0);
  }
  if (response == NULL)
    return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "could not encode MCP response");
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  if (result != MCP_SERVER_PARSE_ERROR)
    httpd_resp_set_hdr(request, "MCP-Protocol-Version",
                       MCP_SERVER_PROTOCOL_VERSION);
  esp_err_t send_result = ESP_OK;
  if (result == MCP_SERVER_PARSE_ERROR)
    httpd_resp_set_status(request, "400 Bad Request");
  send_result = httpd_resp_sendstr(request, response);
  free(response);
  return send_result;
}
#endif