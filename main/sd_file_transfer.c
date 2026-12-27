#include "sd_file_transfer.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sd_file_protocol.h"
#include "uart_bridge.h"

#define SD_FILE_SESSION_TIMEOUT_MS 2000U
#define SD_FILE_START_TIMEOUT_MS 5000U
#define SD_FILE_MAX_SIZE (8U * 1024U * 1024U)
#define SD_FILE_LIST_PAGE_SIZE 100U
#define SD_FILE_QUERY_MAX (SD_FILE_PROTOCOL_MAX_PATH * 3U + 1U)
#define SD_FILE_QUERY_STRING_MAX 512U
#define SD_APP_MANIFEST_MAX 4096U
#define SD_APP_DIRECTORY "companion/apps"
#define SD_APP_DIRECTORY_LENGTH (sizeof(SD_APP_DIRECTORY) - 1U)
#define SD_APP_CATALOG_PATH "companion/apps/manifest.json"
#define SD_APP_CATALOG_FORMAT "dipstick-app-catalog-v1"
#define SD_APP_CATALOG_MAX_APPS 64U
#define SD_APP_PATH_PREFIX "companion/apps/"
#define SD_APP_PATH_PREFIX_LENGTH (sizeof(SD_APP_PATH_PREFIX) - 1U)
#define SD_APP_CAPABILITY_LENGTH 32U
#define SD_APP_CAPABILITY_COUNT 8U
#define SD_APP_CAPABILITY_TTL_US (10ULL * 60ULL * 1000000ULL)
#define SD_APP_ROUTE_PATH_MAX \
  (SD_FILE_PROTOCOL_MAX_PATH + SD_APP_CAPABILITY_LENGTH + 2U)

static const char *TAG = "sd_file_transfer";

typedef struct {
  bool active;
  bool locked;
  uint8_t nak_code;
  uint16_t response_sequence;
  uint32_t response_offset;
} sd_file_session_t;

typedef struct {
  char name[81];
  char version[33];
  char description[257];
  char entry[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  char thumbnail[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  char git_url[257];
  bool requires_login;
  bool has_git_url;
} sd_app_manifest_t;

typedef struct {
  char (*items)[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  size_t count;
  size_t capacity;
} sd_app_id_list_t;

typedef struct {
  char token[SD_APP_CAPABILITY_LENGTH + 1U];
  char app_id[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  int64_t expires_at;
} sd_app_capability_t;

static sd_app_capability_t app_capabilities[SD_APP_CAPABILITY_COUNT];

static bool hex_value(char ch, uint8_t *value);
static bool same_data_frame(const sd_file_frame_t *left,
                            const sd_file_frame_t *right);
static esp_err_t write_frame(const sd_file_frame_t *frame);
static esp_err_t read_frame(sd_file_session_t *session, sd_file_frame_t *frame,
                            uint32_t timeout_ms, bool allow_text);
static esp_err_t expect_ack(sd_file_session_t *session, uint16_t sequence,
                            uint32_t offset, uint16_t payload_length,
                            sd_file_frame_t *response, uint32_t timeout_ms);
static esp_err_t session_begin(sd_file_session_t *session);
static esp_err_t session_end(sd_file_session_t *session, uint16_t sequence,
                             uint32_t offset);
static esp_err_t get_file_metadata(sd_file_session_t *session,
                                   const char *path, size_t path_length,
                                   uint32_t *file_size);

static esp_err_t send_error(httpd_req_t *request, const char *status,
                            const char *message)
{
  httpd_resp_set_status(request, status);
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, message);
}

static esp_err_t send_json(httpd_req_t *request, cJSON *json)
{
  char *text = cJSON_PrintUnformatted(json);
  cJSON_Delete(json);
  if (text == NULL)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"out of memory\"}");
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  esp_err_t err = httpd_resp_sendstr(request, text);
  free(text);
  return err;
}

static bool app_request_authorized(httpd_req_t *request)
{
  const bool *authorized = request->user_ctx;
  return authorized != NULL && *authorized;
}

static esp_err_t app_authorization_required(httpd_req_t *request)
{
  httpd_resp_set_hdr(request, "WWW-Authenticate", "Bearer");
  return send_error(request, "401 Unauthorized", "{\"error\":\"unauthorized\"}");
}

static bool app_text_value(const cJSON *object, const char *name,
                           size_t maximum_length, const char **value)
{
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (!cJSON_IsString(item) || item->valuestring == NULL)
    return false;
  size_t length = strlen(item->valuestring);
  if (length == 0 || length > maximum_length)
    return false;
  for (size_t i = 0; i < length; i++) {
    unsigned char ch = (unsigned char)item->valuestring[i];
    if (ch < 0x20U || ch == 0x7fU)
      return false;
  }
  *value = item->valuestring;
  return true;
}

static bool app_file_path_valid(const char *path)
{
  return path != NULL &&
         sd_file_protocol_path_valid(path, strlen(path), false);
}

static const char *app_content_type(const char *path)
{
  const char *extension = strrchr(path, '.');
  if (extension == NULL)
    return NULL;
  extension++;
  if (strcasecmp(extension, "html") == 0 || strcasecmp(extension, "htm") == 0)
    return "text/html; charset=utf-8";
  if (strcasecmp(extension, "css") == 0)
    return "text/css; charset=utf-8";
  if (strcasecmp(extension, "js") == 0 || strcasecmp(extension, "mjs") == 0)
    return "application/javascript; charset=utf-8";
  if (strcasecmp(extension, "json") == 0)
    return "application/json; charset=utf-8";
  if (strcasecmp(extension, "png") == 0)
    return "image/png";
  if (strcasecmp(extension, "jpg") == 0 || strcasecmp(extension, "jpeg") == 0)
    return "image/jpeg";
  if (strcasecmp(extension, "gif") == 0)
    return "image/gif";
  if (strcasecmp(extension, "svg") == 0)
    return "image/svg+xml";
  if (strcasecmp(extension, "webp") == 0)
    return "image/webp";
  if (strcasecmp(extension, "ico") == 0)
    return "image/x-icon";
  return NULL;
}

static bool app_manifest_parse(const uint8_t *data, size_t data_length,
                               sd_app_manifest_t *manifest)
{
  if (data == NULL || data_length == 0 || data_length > SD_APP_MANIFEST_MAX)
    return false;
  char *json_text = malloc(data_length + 1U);
  if (json_text == NULL)
    return false;
  memcpy(json_text, data, data_length);
  json_text[data_length] = '\0';
  const char *format_value;
  const char *name;
  const char *version;
  const char *description;
  const char *entry;
  const char *thumbnail;
  const cJSON *requires_login;
  const cJSON *git_url;
  cJSON *json = cJSON_ParseWithLengthOpts(json_text, data_length + 1U, NULL, true);
  free(json_text);
  if (json == NULL || !cJSON_IsObject(json) ||
      !app_text_value(json, "format", 32U, &format_value) ||
      strcmp(format_value, "dipstick-app-v1") != 0 ||
      !app_text_value(json, "name", 80U, &name) ||
      !app_text_value(json, "version", 32U, &version) ||
      !app_text_value(json, "description", 256U, &description) ||
      !app_text_value(json, "entry", SD_FILE_PROTOCOL_MAX_PATH, &entry) ||
      !app_text_value(json, "thumbnail", SD_FILE_PROTOCOL_MAX_PATH, &thumbnail) ||
      !app_file_path_valid(entry) || !app_file_path_valid(thumbnail)) {
    cJSON_Delete(json);
    return false;
  }
  requires_login = cJSON_GetObjectItemCaseSensitive(json, "requiresLogin");
  if (!cJSON_IsBool(requires_login)) {
    cJSON_Delete(json);
    return false;
  }
  git_url = cJSON_GetObjectItemCaseSensitive(json, "gitUrl");
  if (git_url != NULL && !cJSON_IsString(git_url)) {
    cJSON_Delete(json);
    return false;
  }
  if (cJSON_IsString(git_url)) {
    const char *git = git_url->valuestring;
    size_t git_length = git != NULL ? strlen(git) : 0;
    if (git == NULL || git_length == 0 || git_length > sizeof(manifest->git_url) - 1U ||
        (strncmp(git, "https://", 8U) != 0 && strncmp(git, "http://", 7U) != 0)) {
      cJSON_Delete(json);
      return false;
    }
    memcpy(manifest->git_url, git, git_length + 1U);
    manifest->has_git_url = true;
  } else {
    manifest->has_git_url = false;
  }
  if (app_content_type(entry) == NULL ||
      strncmp(app_content_type(entry), "text/html", 9U) != 0 ||
      app_content_type(thumbnail) == NULL ||
      strncmp(app_content_type(thumbnail), "image/", 6U) != 0) {
    cJSON_Delete(json);
    return false;
  }
  memcpy(manifest->name, name, strlen(name) + 1U);
  memcpy(manifest->version, version, strlen(version) + 1U);
  memcpy(manifest->description, description, strlen(description) + 1U);
  memcpy(manifest->entry, entry, strlen(entry) + 1U);
  memcpy(manifest->thumbnail, thumbnail, strlen(thumbnail) + 1U);
  manifest->requires_login = cJSON_IsTrue(requires_login);
  cJSON_Delete(json);
  return true;
}

static bool decode_app_uri(const char *encoded, size_t encoded_length,
                           char *decoded, size_t decoded_capacity)
{
  size_t output_length = 0;
  for (size_t i = 0; i < encoded_length; i++) {
    unsigned char ch = (unsigned char)encoded[i];
    if (ch == '%') {
      uint8_t high, low;
      if (i + 2U >= encoded_length || !hex_value(encoded[i + 1U], &high) ||
          !hex_value(encoded[i + 2U], &low))
        return false;
      ch = (unsigned char)((high << 4) | low);
      i += 2U;
    }
    if (ch == '\0' || output_length + 1U >= decoded_capacity)
      return false;
    decoded[output_length++] = (char)ch;
  }
  decoded[output_length] = '\0';
  return true;
}

static bool append_app_id(sd_app_id_list_t *list, const char *name,
                          size_t name_length)
{
  if (!sd_file_protocol_component_valid(name, name_length))
    return true;
  if (list->count == list->capacity) {
    size_t new_capacity = list->capacity == 0 ? 8U : list->capacity * 2U;
    if (new_capacity < list->capacity ||
        new_capacity > SIZE_MAX / sizeof(*list->items))
      return false;
    void *new_items = realloc(list->items, new_capacity * sizeof(*list->items));
    if (new_items == NULL)
      return false;
    list->items = new_items;
    list->capacity = new_capacity;
  }
  memcpy(list->items[list->count], name, name_length);
  list->items[list->count][name_length] = '\0';
  list->count++;
  return true;
}

static bool app_id_list_contains(const sd_app_id_list_t *list,
                                 const char *app_id)
{
  for (size_t i = 0; i < list->count; i++) {
    if (strcmp(list->items[i], app_id) == 0)
      return true;
  }
  return false;
}

static esp_err_t list_app_ids(sd_app_id_list_t *list, uint8_t *nak_code)
{
  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK) {
    *nak_code = session.nak_code;
    return err;
  }
  uint32_t page_start = 0;
  uint32_t end_offset = 0;
  bool more = false;
  do {
    sd_file_frame_t list_request = {
      .operation = SD_FILE_OP_LIST,
      .sequence = 0,
      .offset = page_start,
      .payload_length = SD_APP_DIRECTORY_LENGTH,
    };
    memcpy(list_request.payload, SD_APP_DIRECTORY, SD_APP_DIRECTORY_LENGTH);
    err = write_frame(&list_request);
    uint32_t next_index = page_start;
    sd_file_frame_t last_data = {0};
    bool have_last_data = false;
    while (err == ESP_OK) {
      sd_file_frame_t response;
      session.response_sequence = (uint16_t)(list_request.sequence +
                                               (uint16_t)(next_index - page_start));
      session.response_offset = next_index;
      err = read_frame(&session, &response, SD_FILE_SESSION_TIMEOUT_MS, false);
      if (err != ESP_OK)
        break;
      if (response.operation == SD_FILE_OP_NAK) {
        session.nak_code = response.payload_length == 1U ? response.payload[0] : 1U;
        err = ESP_FAIL;
        break;
      }
      if (response.operation == SD_FILE_OP_ACK) {
        if (response.sequence != list_request.sequence ||
            response.offset != next_index || response.payload_length != 0)
          err = ESP_ERR_INVALID_RESPONSE;
        end_offset = next_index;
        break;
      }
      if (response.operation != SD_FILE_OP_DATA ||
          response.offset != next_index || next_index == UINT32_MAX) {
        if (response.operation == SD_FILE_OP_DATA && have_last_data &&
            response.offset == last_data.offset &&
            same_data_frame(&response, &last_data)) {
          sd_file_frame_t duplicate_ack = {
            .operation = SD_FILE_OP_ACK,
            .sequence = response.sequence,
            .offset = response.offset,
            .payload_length = 0,
          };
          err = write_frame(&duplicate_ack);
          continue;
        }
        err = ESP_ERR_INVALID_RESPONSE;
        break;
      }
      if (response.sequence != session.response_sequence ||
          response.payload_length < 6U) {
        err = ESP_ERR_INVALID_RESPONSE;
        break;
      }
      size_t name_length = response.payload_length - 5U;
      if (next_index - page_start < SD_FILE_LIST_PAGE_SIZE &&
          (response.payload[0] & 0x10U) != 0 &&
          !append_app_id(list, (const char *)response.payload + 5U, name_length)) {
        err = ESP_ERR_NO_MEM;
        break;
      }
      sd_file_frame_t ack = {
        .operation = SD_FILE_OP_ACK,
        .sequence = response.sequence,
        .offset = response.offset,
        .payload_length = 0,
      };
      err = write_frame(&ack);
      if (err == ESP_OK) {
        last_data = response;
        have_last_data = true;
        next_index++;
      }
    }
    more = err == ESP_OK && end_offset - page_start > SD_FILE_LIST_PAGE_SIZE;
    if (more) {
      if (page_start > UINT32_MAX - SD_FILE_LIST_PAGE_SIZE)
        err = ESP_ERR_INVALID_SIZE;
      else
        page_start += SD_FILE_LIST_PAGE_SIZE;
    }
  } while (err == ESP_OK && more);

  if (err == ESP_OK)
    err = session_end(&session, 0, end_offset);
  else {
    *nak_code = session.nak_code;
    esp_err_t close_err = session_end(&session, 0, end_offset);
    if (close_err != ESP_OK)
      ESP_LOGW(TAG, "Could not close app catalog SD session: %s",
               esp_err_to_name(close_err));
  }
  return err;
}

static esp_err_t read_small_sd_file(const char *path, uint8_t **data,
                                    size_t *data_length, uint8_t *nak_code)
{
  *data = NULL;
  *data_length = 0;
  *nak_code = 0;
  size_t path_length = strlen(path);
  if (!sd_file_protocol_path_valid(path, path_length, false))
    return ESP_ERR_INVALID_ARG;

  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK) {
    *nak_code = session.nak_code;
    return err;
  }
  uint32_t file_size = 0;
  uint16_t sequence = 1;
  err = get_file_metadata(&session, path, path_length, &file_size);
  if (err == ESP_OK && file_size > SD_APP_MANIFEST_MAX)
    err = ESP_ERR_INVALID_SIZE;
  uint8_t *buffer = NULL;
  if (err == ESP_OK) {
    buffer = malloc(file_size == 0 ? 1U : file_size);
    if (buffer == NULL)
      err = ESP_ERR_NO_MEM;
    else
      sequence = 2;
  }

  uint32_t offset = 0;
  sd_file_frame_t last_data = {0};
  bool have_last_data = false;
  while (err == ESP_OK && offset < file_size) {
    sd_file_frame_t data_frame;
    session.response_sequence = sequence;
    session.response_offset = offset;
    err = read_frame(&session, &data_frame, SD_FILE_SESSION_TIMEOUT_MS, false);
    if (err != ESP_OK)
      break;
    if (data_frame.operation == SD_FILE_OP_NAK) {
      session.nak_code = data_frame.payload_length == 1U ? data_frame.payload[0] : 1U;
      err = ESP_FAIL;
      break;
    }
    if (data_frame.operation == SD_FILE_OP_DATA && have_last_data &&
        data_frame.offset == last_data.offset &&
        same_data_frame(&data_frame, &last_data)) {
      sd_file_frame_t duplicate_ack = {
        .operation = SD_FILE_OP_ACK,
        .sequence = data_frame.sequence,
        .offset = data_frame.offset,
        .payload_length = 0,
      };
      err = write_frame(&duplicate_ack);
      continue;
    }
    if (data_frame.operation != SD_FILE_OP_DATA ||
        data_frame.sequence != sequence || data_frame.offset != offset ||
        data_frame.payload_length == 0 ||
        data_frame.payload_length > file_size - offset) {
      err = ESP_ERR_INVALID_RESPONSE;
      break;
    }
    memcpy(buffer + offset, data_frame.payload, data_frame.payload_length);
    sd_file_frame_t ack = {
      .operation = SD_FILE_OP_ACK,
      .sequence = data_frame.sequence,
      .offset = data_frame.offset,
      .payload_length = 0,
    };
    err = write_frame(&ack);
    if (err == ESP_OK) {
      last_data = data_frame;
      have_last_data = true;
      offset += data_frame.payload_length;
      sequence++;
    }
  }
  if (err == ESP_OK) {
    sd_file_frame_t complete;
    err = expect_ack(&session, sequence, file_size, 0, &complete,
                     SD_FILE_SESSION_TIMEOUT_MS);
  }
  if (err == ESP_OK)
    err = session_end(&session, (uint16_t)(sequence + 1U), file_size);
  else {
    *nak_code = session.nak_code;
    esp_err_t close_err = session_end(&session, sequence, offset);
    if (close_err != ESP_OK)
      ESP_LOGW(TAG, "Could not close manifest SD session: %s",
               esp_err_to_name(close_err));
  }
  if (err != ESP_OK) {
    free(buffer);
    return err;
  }
  *data = buffer;
  *data_length = file_size;
  return ESP_OK;
}

static bool app_repository_url_valid(const char *url)
{
  static const char prefix[] = "https://github.com/";
  size_t length = strlen(url);
  if (length <= sizeof(prefix) - 1U || length > 256U ||
      strncmp(url, prefix, sizeof(prefix) - 1U) != 0 ||
      url[length - 1U] == '/')
    return false;
  const char *owner = url + sizeof(prefix) - 1U;
  const char *repository = strchr(owner, '/');
  if (repository == NULL || repository == owner || repository[1] == '\0' ||
      strchr(repository + 1U, '/') != NULL || strchr(url, '?') != NULL ||
      strchr(url, '#') != NULL)
    return false;
  return true;
}

static bool app_catalog_parse(const uint8_t *data, size_t data_length,
                               sd_app_id_list_t *app_ids)
{
  if (data == NULL || data_length == 0 || data_length > SD_APP_MANIFEST_MAX)
    return false;
  char *json_text = malloc(data_length + 1U);
  if (json_text == NULL)
    return false;
  memcpy(json_text, data, data_length);
  json_text[data_length] = '\0';
  cJSON *json = cJSON_ParseWithLengthOpts(json_text, data_length + 1U, NULL,
                                          true);
  free(json_text);
  const char *format = NULL;
  const cJSON *apps = json != NULL
                          ? cJSON_GetObjectItemCaseSensitive(json, "apps")
                          : NULL;
  bool valid = json != NULL && cJSON_IsObject(json) &&
               app_text_value(json, "format", 32U, &format) &&
               strcmp(format, SD_APP_CATALOG_FORMAT) == 0 &&
               cJSON_IsArray(apps) &&
               (size_t)cJSON_GetArraySize(apps) <= SD_APP_CATALOG_MAX_APPS;
  for (const cJSON *item = valid ? apps->child : NULL;
       item != NULL && valid; item = item->next) {
    const char *app_id = NULL;
    const char *git_url = NULL;
    size_t app_id_length;
    if (!cJSON_IsObject(item) || cJSON_GetArraySize(item) != 2 ||
        !app_text_value(item, "id", SD_FILE_PROTOCOL_MAX_PATH, &app_id) ||
        !app_text_value(item, "gitUrl", 256U, &git_url) ||
        !sd_file_protocol_component_valid(app_id, strlen(app_id)) ||
        !app_repository_url_valid(git_url)) {
      valid = false;
      break;
    }
    app_id_length = strlen(app_id);
    if (app_id_list_contains(app_ids, app_id) ||
        !append_app_id(app_ids, app_id, app_id_length))
      valid = false;
  }
  cJSON_Delete(json);
  return valid;
}

static esp_err_t read_app_catalog(sd_app_id_list_t *app_ids,
                                  uint8_t *nak_code)
{
  uint8_t *data = NULL;
  size_t data_length = 0;
  esp_err_t err = read_small_sd_file(SD_APP_CATALOG_PATH, &data,
                                     &data_length, nak_code);
  if (err == ESP_OK && !app_catalog_parse(data, data_length, app_ids))
    err = ESP_ERR_INVALID_RESPONSE;
  free(data);
  return err;
}

static bool read_app_manifest(const char *app_id, sd_app_manifest_t *manifest,
                              uint8_t *nak_code)
{
  char path[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  int path_length = snprintf(path, sizeof(path), "%s%s/manifest.json",
                             SD_APP_PATH_PREFIX, app_id);
  if (path_length < 0 || (size_t)path_length >= sizeof(path))
    return false;
  uint8_t *data;
  size_t data_length;
  esp_err_t err = read_small_sd_file(path, &data, &data_length, nak_code);
  if (err != ESP_OK)
    return false;
  bool valid = app_manifest_parse(data, data_length, manifest);
  free(data);
  return valid;
}

static bool add_app_to_catalog(cJSON *apps, const char *app_id,
                               const sd_app_manifest_t *manifest)
{
  cJSON *item = cJSON_CreateObject();
  if (item == NULL)
    return false;
  bool ok = cJSON_AddStringToObject(item, "id", app_id) != NULL &&
            cJSON_AddStringToObject(item, "name", manifest->name) != NULL &&
            cJSON_AddStringToObject(item, "version", manifest->version) != NULL &&
            cJSON_AddStringToObject(item, "description", manifest->description) != NULL &&
            cJSON_AddStringToObject(item, "entry", manifest->entry) != NULL &&
            cJSON_AddStringToObject(item, "thumbnail", manifest->thumbnail) != NULL &&
            cJSON_AddBoolToObject(item, "requiresLogin",
                                  manifest->requires_login) != NULL;
  if (ok && manifest->has_git_url)
    ok = cJSON_AddStringToObject(item, "gitUrl", manifest->git_url) != NULL;
  if (!ok) {
    cJSON_Delete(item);
    return false;
  }
  cJSON_AddItemToArray(apps, item);
  return true;
}

esp_err_t sd_app_catalog_handler(httpd_req_t *request)
{
  sd_app_id_list_t installed_app_ids = {0};
  sd_app_id_list_t app_ids = {0};
  uint8_t nak_code = 0;
  esp_err_t err = list_app_ids(&installed_app_ids, &nak_code);
  if (err != ESP_OK && nak_code != 5U) {
    free(installed_app_ids.items);
    if (nak_code == 7U || err == ESP_ERR_INVALID_STATE)
      return send_error(request, "503 Service Unavailable",
                        "{\"error\":\"NanoVNA-H4 SD file service is busy\"}");
    return send_error(request, "502 Bad Gateway",
                      "{\"error\":\"could not read the SD application directory\"}");
  }
  nak_code = 0;
  err = read_app_catalog(&app_ids, &nak_code);
  if (err != ESP_OK && nak_code != 5U) {
    free(installed_app_ids.items);
    free(app_ids.items);
    if (nak_code == 7U || err == ESP_ERR_INVALID_STATE)
      return send_error(request, "503 Service Unavailable",
                        "{\"error\":\"NanoVNA-H4 SD file service is busy\"}");
    return send_error(request, "502 Bad Gateway",
                      "{\"error\":\"could not read the SD application catalog\"}");
  }

  cJSON *json = cJSON_CreateObject();
  cJSON *apps = json != NULL ? cJSON_AddArrayToObject(json, "apps") : NULL;
  if (json == NULL || apps == NULL) {
    cJSON_Delete(json);
    free(installed_app_ids.items);
    free(app_ids.items);
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"out of memory\"}");
  }
  bool authorized = app_request_authorized(request);
  for (size_t i = 0; i < app_ids.count; i++) {
    if (!app_id_list_contains(&installed_app_ids, app_ids.items[i]))
      continue;
    sd_app_manifest_t manifest = {0};
    nak_code = 0;
    if (!read_app_manifest(app_ids.items[i], &manifest, &nak_code)) {
      if (nak_code != 0 && nak_code != 5U) {
        cJSON_Delete(json);
        free(installed_app_ids.items);
        free(app_ids.items);
        return send_error(request, "502 Bad Gateway",
                          "{\"error\":\"could not read an SD application manifest\"}");
      }
      continue;
    }
    if (manifest.requires_login && !authorized)
      continue;
    if (!add_app_to_catalog(apps, app_ids.items[i], &manifest)) {
      cJSON_Delete(json);
      free(installed_app_ids.items);
      free(app_ids.items);
      return send_error(request, "500 Internal Server Error",
                        "{\"error\":\"out of memory\"}");
    }
  }
  free(installed_app_ids.items);
  free(app_ids.items);
  return send_json(request, json);
}

static esp_err_t issue_app_capability(httpd_req_t *request, const char *app_id)
{
  sd_app_manifest_t manifest = {0};
  uint8_t nak_code = 0;
  if (!read_app_manifest(app_id, &manifest, &nak_code)) {
    if (nak_code != 0 && nak_code != 5U)
      return send_error(request, "502 Bad Gateway",
                        "{\"error\":\"could not read the SD application manifest\"}");
    return send_error(request, "404 Not Found",
                      "{\"error\":\"application was not found or has an invalid manifest\"}");
  }
  if (!manifest.requires_login)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"public applications do not need a capability\"}");

  int64_t now = esp_timer_get_time();
  size_t slot = SD_APP_CAPABILITY_COUNT;
  for (size_t i = 0; i < SD_APP_CAPABILITY_COUNT; i++) {
    if (app_capabilities[i].expires_at <= now) {
      slot = i;
      break;
    }
  }
  if (slot == SD_APP_CAPABILITY_COUNT)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"too many active application capabilities\"}");

  char token[SD_APP_CAPABILITY_LENGTH + 1U];
  bool unique = false;
  for (unsigned attempt = 0; attempt < 4U && !unique; attempt++) {
    snprintf(token, sizeof(token), "%08x%08x%08x%08x",
             (unsigned)esp_random(), (unsigned)esp_random(),
             (unsigned)esp_random(), (unsigned)esp_random());
    unique = true;
    for (size_t i = 0; i < SD_APP_CAPABILITY_COUNT; i++) {
      if (i != slot && app_capabilities[i].expires_at > now &&
          strcmp(app_capabilities[i].token, token) == 0) {
        unique = false;
        break;
      }
    }
  }
  if (!unique)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"could not allocate an application capability\"}");

  memcpy(app_capabilities[slot].token, token, sizeof(token));
  memcpy(app_capabilities[slot].app_id, app_id, strlen(app_id) + 1U);
  app_capabilities[slot].expires_at = now + (int64_t)SD_APP_CAPABILITY_TTL_US;
  cJSON *json = cJSON_CreateObject();
  if (json == NULL ||
      cJSON_AddStringToObject(json, "capability", token) == NULL ||
      cJSON_AddNumberToObject(json, "expiresIn", 600) == NULL) {
    cJSON_Delete(json);
    memset(&app_capabilities[slot], 0, sizeof(app_capabilities[slot]));
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"out of memory\"}");
  }
  return send_json(request, json);
}

esp_err_t sd_app_access_handler(httpd_req_t *request)
{
  if (request->content_len <= 0 || request->content_len > 256)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"application id is required\"}");
  char body[257];
  size_t received = 0;
  while (received < (size_t)request->content_len) {
    int amount = httpd_req_recv(request, body + received,
                                (size_t)request->content_len - received);
    if (amount <= 0)
      return send_error(request, "400 Bad Request",
                        "{\"error\":\"incomplete request body\"}");
    received += (size_t)amount;
  }
  cJSON *json = cJSON_ParseWithLength(body, received);
  const cJSON *app_id_item = json != NULL
      ? cJSON_GetObjectItemCaseSensitive(json, "appId") : NULL;
  const char *app_id = cJSON_IsString(app_id_item) ? app_id_item->valuestring : NULL;
  size_t app_id_length = app_id != NULL ? strlen(app_id) : 0;
  if (app_id == NULL ||
      !sd_file_protocol_component_valid(app_id, app_id_length)) {
    cJSON_Delete(json);
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid application id\"}");
  }
  char app_id_copy[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  memcpy(app_id_copy, app_id, app_id_length);
  app_id_copy[app_id_length] = '\0';
  cJSON_Delete(json);
  return issue_app_capability(request, app_id_copy);
}

static bool hex_value(char ch, uint8_t *value)
{
  if (ch >= '0' && ch <= '9')
    *value = (uint8_t)(ch - '0');
  else if (ch >= 'a' && ch <= 'f')
    *value = (uint8_t)(ch - 'a' + 10);
  else if (ch >= 'A' && ch <= 'F')
    *value = (uint8_t)(ch - 'A' + 10);
  else
    return false;
  return true;
}

static bool query_path(httpd_req_t *request, char path[SD_FILE_QUERY_MAX],
                       size_t *path_length, bool allow_root)
{
  char query[SD_FILE_QUERY_STRING_MAX];
  char encoded[SD_FILE_QUERY_MAX];
  size_t query_length = httpd_req_get_url_query_len(request);
  bool has_path = false;
  if (query_length >= sizeof(query) ||
      (query_length > 0 &&
       httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK))
    return false;
  if (query_length > 0) {
    esp_err_t query_err = httpd_query_key_value(query, "path", encoded,
                                                sizeof(encoded));
    if (query_err == ESP_OK)
      has_path = true;
    else if (query_err != ESP_ERR_NOT_FOUND)
      return false;
  }
  if (!has_path) {
    if (!allow_root)
      return false;
    path[0] = '\0';
    *path_length = 0;
    return true;
  }

  size_t input_length = strlen(encoded);
  size_t output_length = 0;
  for (size_t i = 0; i < input_length; i++) {
    uint8_t ch = (uint8_t)encoded[i];
    if (ch == '+') {
      ch = ' ';
    } else if (ch == '%') {
      uint8_t high, low;
      if (i + 2U >= input_length || !hex_value(encoded[i + 1U], &high) ||
          !hex_value(encoded[i + 2U], &low))
        return false;
      ch = (uint8_t)((high << 4) | low);
      i += 2U;
    }
    if (ch == '\0' || output_length >= SD_FILE_PROTOCOL_MAX_PATH)
      return false;
    path[output_length++] = (char)ch;
  }
  path[output_length] = '\0';
  *path_length = output_length;
  return sd_file_protocol_path_valid(path, output_length, allow_root);
}

static bool query_u32(httpd_req_t *request, const char *key, uint32_t *value,
                      uint32_t fallback)
{
  char query[SD_FILE_QUERY_STRING_MAX];
  char text[16];
  size_t query_length = httpd_req_get_url_query_len(request);
  if (query_length == 0) {
    *value = fallback;
    return true;
  }
  if (query_length >= sizeof(query) ||
      httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK)
    return false;
  esp_err_t query_err = httpd_query_key_value(query, key, text, sizeof(text));
  if (query_err == ESP_ERR_NOT_FOUND) {
    *value = fallback;
    return true;
  }
  if (query_err != ESP_OK)
    return false;
  if (*text == '\0')
    return false;
  uint32_t parsed = 0;
  for (const char *p = text; *p != '\0'; p++) {
    if (*p < '0' || *p > '9')
      return false;
    uint32_t digit = (uint32_t)(*p - '0');
    if (parsed > (UINT32_MAX - digit) / 10U)
      return false;
    parsed = parsed * 10U + digit;
  }
  *value = parsed;
  return true;
}

static bool query_overwrite(httpd_req_t *request, bool *overwrite)
{
  char query[SD_FILE_QUERY_STRING_MAX];
  char value[8];
  size_t query_length = httpd_req_get_url_query_len(request);
  *overwrite = false;
  if (query_length == 0)
    return true;
  if (query_length >= sizeof(query) ||
      httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK)
    return false;
  esp_err_t query_err = httpd_query_key_value(query, "overwrite", value,
                                              sizeof(value));
  if (query_err == ESP_ERR_NOT_FOUND)
    return true;
  if (query_err != ESP_OK)
    return false;
  if (strcmp(value, "true") == 0)
    *overwrite = true;
  else if (strcmp(value, "false") != 0)
    return false;
  return true;
}

static bool query_confirm(httpd_req_t *request)
{
  char query[SD_FILE_QUERY_STRING_MAX];
  char value[8];
  size_t query_length = httpd_req_get_url_query_len(request);
  if (query_length == 0 || query_length >= sizeof(query) ||
      httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK)
    return false;
  return httpd_query_key_value(query, "confirm", value, sizeof(value)) == ESP_OK &&
         strcmp(value, "true") == 0;
}

static esp_err_t write_frame(const sd_file_frame_t *frame)
{
  uint8_t wire[SD_FILE_PROTOCOL_MAX_WIRE];
  size_t wire_length;
  if (!sd_file_protocol_encode(frame, wire, sizeof(wire), &wire_length))
    return ESP_ERR_INVALID_ARG;
  uint32_t baud = uart_bridge_baud();
  if (baud == 0)
    return ESP_ERR_INVALID_STATE;
  uint64_t transmit_ms =
      ((uint64_t)wire_length * 10000U + baud - 1U) / baud;
  if (transmit_ms > UINT32_MAX - 1000U)
    return ESP_ERR_INVALID_SIZE;
  uint32_t timeout_ms = (uint32_t)transmit_ms + 1000U;
  if (timeout_ms < SD_FILE_SESSION_TIMEOUT_MS)
    timeout_ms = SD_FILE_SESSION_TIMEOUT_MS;
  return uart_bridge_raw_write(wire, wire_length,
                               timeout_ms);
}

static esp_err_t read_frame(sd_file_session_t *session,
                            sd_file_frame_t *frame, uint32_t timeout_ms,
                            bool allow_text_prefix)
{
  uint8_t wire[SD_FILE_PROTOCOL_MAX_WIRE];
  size_t wire_length = 0;
  bool prefix = allow_text_prefix;
  while (true) {
    uint8_t byte;
    esp_err_t err = uart_bridge_raw_read(&byte, 1U, timeout_ms);
    if (err != ESP_OK)
      return err;
    if (prefix && wire_length == 0 &&
        ((byte >= 0x20U && byte <= 0x7eU) || byte == '\r' || byte == '\n' ||
         byte == '\t'))
      continue;
    prefix = false;
    if (wire_length >= sizeof(wire))
      return ESP_ERR_INVALID_SIZE;
    wire[wire_length++] = byte;
    if (byte != 0)
      continue;
    if (sd_file_protocol_decode(wire, wire_length, frame))
      return ESP_OK;

    sd_file_frame_t nak = {
      .operation = SD_FILE_OP_NAK,
      .sequence = session->response_sequence,
      .offset = session->response_offset,
      .payload_length = 1,
      .payload = {2},
    };
    if (write_frame(&nak) != ESP_OK)
      return ESP_FAIL;
    wire_length = 0;
    prefix = false;
  }
}

static esp_err_t expect_ack(sd_file_session_t *session, uint16_t sequence,
                            uint32_t offset, uint16_t payload_length,
                            sd_file_frame_t *response, uint32_t timeout_ms)
{
  session->response_sequence = sequence;
  session->response_offset = offset;
  esp_err_t err = read_frame(session, response, timeout_ms, false);
  if (err != ESP_OK)
    return err;
  if (response->operation == SD_FILE_OP_NAK) {
    session->nak_code = response->payload_length == 1U ? response->payload[0] : 1U;
    return ESP_FAIL;
  }
  if (response->operation != SD_FILE_OP_ACK ||
      response->sequence != sequence || response->offset != offset ||
      response->payload_length != payload_length)
    return ESP_ERR_INVALID_RESPONSE;
  return ESP_OK;
}

static esp_err_t session_begin(sd_file_session_t *session)
{
  memset(session, 0, sizeof(*session));
  esp_err_t err = uart_bridge_raw_session_acquire();
  if (err != ESP_OK)
    return err;
  session->locked = true;
  static const uint8_t command[] = "dtapi file\r";
  err = uart_bridge_raw_write(command, sizeof(command) - 1U,
                              SD_FILE_SESSION_TIMEOUT_MS);
  if (err == ESP_OK) {
    session->response_sequence = 0;
    session->response_offset = 0;
    sd_file_frame_t response;
    err = read_frame(session, &response, SD_FILE_START_TIMEOUT_MS, true);
    if (err == ESP_OK) {
      if (response.operation == SD_FILE_OP_NAK) {
        session->nak_code = response.payload_length == 1U ?
                            response.payload[0] : 1U;
        err = ESP_FAIL;
      } else if (response.operation != SD_FILE_OP_ACK ||
                 response.sequence != 0 || response.offset != 0 ||
                 response.payload_length != 0) {
        err = ESP_ERR_INVALID_RESPONSE;
      } else {
        session->active = true;
      }
    }
  }
  if (err != ESP_OK) {
    uart_bridge_raw_session_release();
    session->locked = false;
  }
  return err;
}

static esp_err_t session_end(sd_file_session_t *session, uint16_t sequence,
                             uint32_t offset)
{
  esp_err_t err = ESP_OK;
  if (session->active) {
    sd_file_frame_t abort_frame = {
      .operation = SD_FILE_OP_ABORT,
      .sequence = sequence,
      .offset = offset,
      .payload_length = 0,
    };
    err = write_frame(&abort_frame);
    if (err == ESP_OK) {
      sd_file_frame_t response;
      err = expect_ack(session, sequence, offset, 0, &response,
                       SD_FILE_SESSION_TIMEOUT_MS);
    }
    session->active = false;
  }
  if (session->locked) {
    esp_err_t release_err = uart_bridge_raw_session_release();
    if (err == ESP_OK)
      err = release_err;
    session->locked = false;
  }
  return err;
}

static esp_err_t session_failure(httpd_req_t *request,
                                 sd_file_session_t *session, esp_err_t err,
                                 uint16_t sequence, uint32_t offset)
{
  uint8_t nak_code = session->nak_code;
  session_end(session, sequence, offset);
  if (nak_code == 5U)
    return send_error(request, "404 Not Found",
                      "{\"error\":\"SD file or directory was not found\"}");
  if (nak_code == 6U)
    return send_error(request, "409 Conflict",
                      "{\"error\":\"SD path already exists\"}");
  if (nak_code == 7U)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"SD file service is busy\"}");
  if (nak_code == 9U)
    return send_error(request, "409 Conflict",
                      "{\"error\":\"NanoVNA-H4 SD file transfer state is invalid\"}");
  if (nak_code == 10U)
    return send_error(request, "504 Gateway Timeout",
                      "{\"error\":\"NanoVNA-H4 SD file transfer timed out\"}");
  if (nak_code == 3U)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"NanoVNA-H4 rejected the SD file size or offset\"}");
  if (nak_code == 11U || err == ESP_ERR_INVALID_SIZE)
    return send_error(request, "413 Payload Too Large",
                      "{\"error\":\"file or path exceeds DTAPI limits\"}");
  if (nak_code == 12U)
    return send_error(request, "409 Conflict",
                      "{\"error\":\"SD path is a directory; only files can be deleted\"}");
  if (nak_code == 1U)
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"NanoVNA-H4 rejected the SD file request\"}");
  if (err == ESP_ERR_TIMEOUT)
    return send_error(request, "504 Gateway Timeout",
                      "{\"error\":\"NanoVNA-H4 SD file transfer timed out\"}");
  if (err == ESP_ERR_INVALID_STATE)
    return send_error(request, "503 Service Unavailable",
                      "{\"error\":\"NanoVNA-H4 UART is busy\"}");
  return send_error(request, "502 Bad Gateway",
                    "{\"error\":\"NanoVNA-H4 SD file protocol error; verify DTAPI/1 SD assets support\"}");
}

static bool add_list_entry(cJSON *entries, const sd_file_frame_t *frame,
                           bool root_directory)
{
  if (frame->payload_length < 6U)
    return false;
  size_t name_length = frame->payload_length - 5U;
  const char *entry_name = (const char *)frame->payload + 5U;
  if (!sd_file_protocol_component_valid(entry_name, name_length))
    return false;
  if (root_directory &&
      !sd_file_protocol_path_valid(entry_name, name_length, false))
    return true;
  char name[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  memcpy(name, entry_name, name_length);
  name[name_length] = '\0';
  uint32_t size = (uint32_t)frame->payload[1] |
                  ((uint32_t)frame->payload[2] << 8) |
                  ((uint32_t)frame->payload[3] << 16) |
                  ((uint32_t)frame->payload[4] << 24);
  cJSON *entry = cJSON_CreateObject();
  if (entry == NULL)
    return false;
  if (!cJSON_AddStringToObject(entry, "name", name) ||
      !cJSON_AddNumberToObject(entry, "size", size) ||
      !cJSON_AddBoolToObject(entry, "directory",
                             (frame->payload[0] & 0x10U) != 0)) {
    cJSON_Delete(entry);
    return false;
  }
  cJSON_AddItemToArray(entries, entry);
  return true;
}

static bool same_data_frame(const sd_file_frame_t *left,
                            const sd_file_frame_t *right)
{
  return left->operation == right->operation &&
         left->sequence == right->sequence && left->offset == right->offset &&
         left->payload_length == right->payload_length &&
         memcmp(left->payload, right->payload, left->payload_length) == 0;
}

esp_err_t sd_file_list_handler(httpd_req_t *request)
{
  char path[SD_FILE_QUERY_MAX];
  size_t path_length;
  uint32_t start_index;
  if (!query_path(request, path, &path_length, true) ||
      !query_u32(request, "offset", &start_index, 0))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid SD directory or offset\"}");

  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK)
    return session_failure(request, &session, err, 0, 0);

  sd_file_frame_t list = {
    .operation = SD_FILE_OP_LIST,
    .sequence = 0,
    .offset = start_index,
    .payload_length = (uint16_t)path_length,
  };
  memcpy(list.payload, path, path_length);
  err = write_frame(&list);
  cJSON *json = err == ESP_OK ? cJSON_CreateObject() : NULL;
  cJSON *entries = json != NULL ? cJSON_AddArrayToObject(json, "entries") : NULL;
  if (err == ESP_OK && (json == NULL || entries == NULL))
    err = ESP_ERR_NO_MEM;

  uint32_t next_index = start_index;
  sd_file_frame_t last_data = {0};
  bool have_last_data = false;
  while (err == ESP_OK) {
    sd_file_frame_t response;
    session.response_sequence =
        (uint16_t)(list.sequence + (uint16_t)(next_index - start_index));
    session.response_offset = next_index;
    err = read_frame(&session, &response, SD_FILE_SESSION_TIMEOUT_MS, false);
    if (err != ESP_OK)
      break;
    if (response.operation == SD_FILE_OP_NAK) {
      session.nak_code = response.payload_length == 1U ? response.payload[0] : 1U;
      err = ESP_FAIL;
      break;
    }
    if (response.operation == SD_FILE_OP_ACK) {
      if (response.sequence != list.sequence || response.offset != next_index ||
          response.payload_length != 0)
        err = ESP_ERR_INVALID_RESPONSE;
      break;
    }
    if (response.operation != SD_FILE_OP_DATA ||
        response.offset != next_index || next_index == UINT32_MAX) {
      if (response.operation == SD_FILE_OP_DATA && have_last_data &&
          response.offset == last_data.offset &&
          same_data_frame(&response, &last_data)) {
        sd_file_frame_t duplicate_ack = {
          .operation = SD_FILE_OP_ACK,
          .sequence = response.sequence,
          .offset = response.offset,
          .payload_length = 0,
        };
        err = write_frame(&duplicate_ack);
        continue;
      }
      err = ESP_ERR_INVALID_RESPONSE;
      break;
    }
    if (response.sequence != session.response_sequence) {
      err = ESP_ERR_INVALID_RESPONSE;
      break;
    }
    if (next_index - start_index < SD_FILE_LIST_PAGE_SIZE &&
        !add_list_entry(entries, &response, path_length == 0)) {
      err = ESP_ERR_INVALID_RESPONSE;
      break;
    }
    sd_file_frame_t ack = {
      .operation = SD_FILE_OP_ACK,
      .sequence = response.sequence,
      .offset = response.offset,
      .payload_length = 0,
    };
    err = write_frame(&ack);
    if (err == ESP_OK) {
      last_data = response;
      have_last_data = true;
    }
    next_index++;
  }

  bool more = next_index - start_index > SD_FILE_LIST_PAGE_SIZE;
  uint32_t page_end = more ? start_index + SD_FILE_LIST_PAGE_SIZE : next_index;
  if (err != ESP_OK) {
    cJSON_Delete(json);
    return session_failure(request, &session, err, 0, next_index);
  }
  err = session_end(&session, 0, next_index);
  if (err != ESP_OK) {
    cJSON_Delete(json);
    return session_failure(request, &session, err, 0, next_index);
  }
  cJSON_AddStringToObject(json, "path", path);
  cJSON_AddNumberToObject(json, "offset", start_index);
  cJSON_AddNumberToObject(json, "next_offset", page_end);
  cJSON_AddBoolToObject(json, "complete", !more);
  return send_json(request, json);
}

static esp_err_t get_file_metadata(sd_file_session_t *session,
                                   const char *path, size_t path_length,
                                   uint32_t *file_size)
{
  sd_file_frame_t get = {
    .operation = SD_FILE_OP_GET,
    .sequence = 1,
    .offset = 0,
    .payload_length = (uint16_t)path_length,
  };
  memcpy(get.payload, path, path_length);
  esp_err_t err = write_frame(&get);
  sd_file_frame_t response;
  if (err == ESP_OK)
    session->response_sequence = get.sequence;
  if (err == ESP_OK)
    session->response_offset = 0;
  if (err == ESP_OK)
    err = read_frame(session, &response, SD_FILE_SESSION_TIMEOUT_MS, false);
  if (err != ESP_OK)
    return err;
  if (response.operation == SD_FILE_OP_NAK) {
    session->nak_code = response.payload_length == 1U ? response.payload[0] : 1U;
    return ESP_FAIL;
  }
  if (response.operation != SD_FILE_OP_ACK ||
      response.sequence != get.sequence || response.payload_length != 1U)
    return ESP_ERR_INVALID_RESPONSE;
  if (response.payload[0] != 0)
    return ESP_ERR_INVALID_RESPONSE;
  *file_size = response.offset;
  return ESP_OK;
}

static esp_err_t stream_sd_file(httpd_req_t *request, const char *path,
                                size_t path_length, const char *content_type)
{
  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK)
    return session_failure(request, &session, err, 0, 0);
  uint32_t file_size = 0;
  err = get_file_metadata(&session, path, path_length, &file_size);
  if (err == ESP_OK && file_size > SD_FILE_MAX_SIZE)
    err = ESP_ERR_INVALID_SIZE;
  if (err != ESP_OK)
    return session_failure(request, &session, err, 1, 0);

  httpd_resp_set_type(request, content_type);
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
  httpd_resp_set_hdr(request, "Connection", "close");
  uint32_t offset = 0;
  uint16_t sequence = 2;
  sd_file_frame_t last_data = {0};
  bool have_last_data = false;
  while (offset < file_size) {
    sd_file_frame_t data;
    session.response_sequence = sequence;
    session.response_offset = offset;
    err = read_frame(&session, &data, SD_FILE_SESSION_TIMEOUT_MS, false);
    if (err != ESP_OK)
      break;
    if (data.operation == SD_FILE_OP_NAK) {
      session.nak_code = data.payload_length == 1U ? data.payload[0] : 1U;
      err = ESP_FAIL;
      break;
    }
    if (data.operation == SD_FILE_OP_DATA && have_last_data &&
        data.offset == last_data.offset && same_data_frame(&data, &last_data)) {
      sd_file_frame_t duplicate_ack = {
        .operation = SD_FILE_OP_ACK,
        .sequence = data.sequence,
        .offset = data.offset,
        .payload_length = 0,
      };
      err = write_frame(&duplicate_ack);
      continue;
    }
    if (data.operation != SD_FILE_OP_DATA || data.sequence != sequence ||
        data.offset != offset || data.payload_length == 0 ||
        data.payload_length > file_size - offset) {
      err = ESP_ERR_INVALID_RESPONSE;
      break;
    }
    err = httpd_resp_send_chunk(request, (const char *)data.payload,
                                data.payload_length);
    if (err != ESP_OK)
      break;
    sd_file_frame_t ack = {
      .operation = SD_FILE_OP_ACK,
      .sequence = data.sequence,
      .offset = data.offset,
      .payload_length = 0,
    };
    err = write_frame(&ack);
    if (err != ESP_OK)
      break;
    last_data = data;
    have_last_data = true;
    offset += data.payload_length;
    sequence++;
  }

  if (err == ESP_OK) {
    sd_file_frame_t complete;
    err = expect_ack(&session, sequence, file_size, 0, &complete,
                     SD_FILE_SESSION_TIMEOUT_MS);
  }
  if (err != ESP_OK) {
    session_end(&session, sequence, offset);
    ESP_LOGW(TAG, "SD app resource download failed at byte %u: %s",
             (unsigned)offset, esp_err_to_name(err));
    return ESP_FAIL;
  }
  err = session_end(&session, (uint16_t)(sequence + 1U), file_size);
  if (err != ESP_OK)
    return ESP_FAIL;
  return httpd_resp_send_chunk(request, NULL, 0);
}

static bool app_capability_matches(const char *token, const char *app_id)
{
  if (token == NULL || strlen(token) != SD_APP_CAPABILITY_LENGTH)
    return false;
  int64_t now = esp_timer_get_time();
  for (size_t i = 0; i < SD_APP_CAPABILITY_COUNT; i++) {
    sd_app_capability_t *capability = &app_capabilities[i];
    if (capability->expires_at <= now) {
      memset(capability, 0, sizeof(*capability));
      continue;
    }
    if (strcmp(capability->app_id, app_id) != 0)
      continue;
    unsigned difference = 0;
    for (size_t j = 0; j < SD_APP_CAPABILITY_LENGTH; j++)
      difference |= (unsigned char)capability->token[j] ^ (unsigned char)token[j];
    if (difference == 0)
      return true;
  }
  return false;
}

static bool app_resource_path(httpd_req_t *request,
                              char app_id[SD_FILE_PROTOCOL_MAX_PATH + 1U],
                              char resource[SD_FILE_PROTOCOL_MAX_PATH + 1U],
                              char sd_path[SD_FILE_PROTOCOL_MAX_PATH + 1U],
                              char capability[SD_APP_CAPABILITY_LENGTH + 1U],
                              bool *uses_capability)
{
  static const char resource_prefix[] = "/api/v1/app-resources/";
  static const char access_prefix[] = "/api/v1/app-access/";
  const char *uri = request->uri;
  const char *encoded;
  *uses_capability = false;
  if (strncmp(uri, resource_prefix, sizeof(resource_prefix) - 1U) == 0) {
    encoded = uri + sizeof(resource_prefix) - 1U;
  } else if (strncmp(uri, access_prefix, sizeof(access_prefix) - 1U) == 0) {
    encoded = uri + sizeof(access_prefix) - 1U;
    *uses_capability = true;
  } else {
    return false;
  }
  const char *query = strchr(encoded, '?');
  size_t encoded_length = query == NULL ? strlen(encoded) : (size_t)(query - encoded);
  char decoded[SD_APP_ROUTE_PATH_MAX + 1U];
  if (!decode_app_uri(encoded, encoded_length, decoded, sizeof(decoded)))
    return false;
  char *app_segment = decoded;
  if (*uses_capability) {
    char *token_separator = strchr(app_segment, '/');
    if (token_separator == NULL ||
        (size_t)(token_separator - app_segment) != SD_APP_CAPABILITY_LENGTH)
      return false;
    *token_separator = '\0';
    for (size_t i = 0; i < SD_APP_CAPABILITY_LENGTH; i++) {
      uint8_t ignored;
      if (!hex_value(app_segment[i], &ignored))
        return false;
    }
    memcpy(capability, app_segment, SD_APP_CAPABILITY_LENGTH + 1U);
    app_segment = token_separator + 1U;
  }
  char *separator = strchr(app_segment, '/');
  if (separator == NULL || separator == app_segment || separator[1] == '\0')
    return false;
  size_t app_id_length = (size_t)(separator - app_segment);
  if (!sd_file_protocol_component_valid(app_segment, app_id_length) ||
      !sd_file_protocol_path_valid(separator + 1U, strlen(separator + 1U), false))
    return false;
  memcpy(app_id, app_segment, app_id_length);
  app_id[app_id_length] = '\0';
  memcpy(resource, separator + 1U, strlen(separator + 1U) + 1U);
  int path_length = snprintf(sd_path, SD_FILE_PROTOCOL_MAX_PATH + 1U,
                             "%s%s/%s", SD_APP_PATH_PREFIX, app_id, resource);
  return path_length > 0 && path_length <= SD_FILE_PROTOCOL_MAX_PATH &&
         sd_file_protocol_path_valid(sd_path, (size_t)path_length, false);
}

esp_err_t sd_app_resource_handler(httpd_req_t *request)
{
  httpd_resp_set_hdr(request, "Access-Control-Allow-Origin", "*");
  char app_id[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  char resource[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  char sd_path[SD_FILE_PROTOCOL_MAX_PATH + 1U];
  char capability[SD_APP_CAPABILITY_LENGTH + 1U] = {0};
  bool uses_capability;
  if (!app_resource_path(request, app_id, resource, sd_path, capability,
                         &uses_capability))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"invalid app id or resource path\"}");
  const char *content_type = app_content_type(resource);
  if (content_type == NULL)
    return send_error(request, "415 Unsupported Media Type",
                      "{\"error\":\"unsupported application resource type\"}");

  sd_app_manifest_t manifest = {0};
  uint8_t nak_code = 0;
  if (!read_app_manifest(app_id, &manifest, &nak_code)) {
    if (nak_code != 0 && nak_code != 5U)
      return send_error(request, "502 Bad Gateway",
                        "{\"error\":\"could not read the SD application manifest\"}");
    return send_error(request, "404 Not Found",
                      "{\"error\":\"application was not found or has an invalid manifest\"}");
  }
  if (uses_capability) {
    if (!manifest.requires_login ||
        !app_capability_matches(capability, app_id))
      return app_authorization_required(request);
  } else if (manifest.requires_login && !app_request_authorized(request)) {
    return app_authorization_required(request);
  }
  return stream_sd_file(request, sd_path, strlen(sd_path), content_type);
}

esp_err_t sd_file_download_handler(httpd_req_t *request)
{
  char path[SD_FILE_QUERY_MAX];
  size_t path_length;
  if (!query_path(request, path, &path_length, false))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"valid SD file path is required\"}");

  return stream_sd_file(request, path, path_length, "application/octet-stream");
}

esp_err_t sd_file_delete_handler(httpd_req_t *request)
{
  char path[SD_FILE_QUERY_MAX];
  size_t path_length;
  if (!query_path(request, path, &path_length, false) || !query_confirm(request))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"valid SD file path and confirm=true are required\"}");

  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK)
    return session_failure(request, &session, err, 0, 0);

  sd_file_frame_t remove = {
    .operation = SD_FILE_OP_DELETE,
    .sequence = 1,
    .offset = 0,
    .payload_length = (uint16_t)path_length,
  };
  memcpy(remove.payload, path, path_length);
  err = write_frame(&remove);
  sd_file_frame_t response;
  if (err == ESP_OK)
    err = expect_ack(&session, remove.sequence, remove.offset, 0, &response,
                     SD_FILE_SESSION_TIMEOUT_MS);
  if (err != ESP_OK)
    return session_failure(request, &session, err, remove.sequence, remove.offset);

  err = session_end(&session, (uint16_t)(remove.sequence + 1U), remove.offset);
  if (err != ESP_OK)
    return send_error(request, "502 Bad Gateway",
                      "{\"error\":\"file was deleted but SD session did not close cleanly\"}");
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"out of memory\"}");
  cJSON_AddBoolToObject(json, "ok", true);
  cJSON_AddStringToObject(json, "path", path);
  return send_json(request, json);
}

esp_err_t sd_file_mkdir_handler(httpd_req_t *request)
{
  char path[SD_FILE_QUERY_MAX];
  size_t path_length;
  if (!query_path(request, path, &path_length, false))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"valid SD directory path is required\"}");

  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK)
    return session_failure(request, &session, err, 0, 0);

  sd_file_frame_t mkdir = {
    .operation = SD_FILE_OP_MKDIR,
    .sequence = 1,
    .offset = 0,
    .payload_length = (uint16_t)path_length,
  };
  memcpy(mkdir.payload, path, path_length);
  err = write_frame(&mkdir);
  sd_file_frame_t response;
  if (err == ESP_OK)
    err = expect_ack(&session, mkdir.sequence, mkdir.offset, 0, &response,
                     SD_FILE_SESSION_TIMEOUT_MS);
  if (err != ESP_OK)
    return session_failure(request, &session, err, mkdir.sequence, mkdir.offset);

  err = session_end(&session, (uint16_t)(mkdir.sequence + 1U), mkdir.offset);
  if (err != ESP_OK)
    return send_error(request, "502 Bad Gateway",
                      "{\"error\":\"directory was created but SD session did not close cleanly\"}");
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"out of memory\"}");
  cJSON_AddBoolToObject(json, "ok", true);
  cJSON_AddStringToObject(json, "path", path);
  return send_json(request, json);
}

static esp_err_t receive_http_body(httpd_req_t *request, uint8_t *buffer,
                                   size_t capacity, size_t *received)
{
  int count = httpd_req_recv(request, (char *)buffer, capacity);
  if (count <= 0)
    return ESP_FAIL;
  *received = (size_t)count;
  return ESP_OK;
}

esp_err_t sd_file_upload_handler(httpd_req_t *request)
{
  char path[SD_FILE_QUERY_MAX];
  size_t path_length;
  bool overwrite;
  if (!query_path(request, path, &path_length, false) ||
      !query_overwrite(request, &overwrite))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"valid SD file path and overwrite flag are required\"}");
  if (request->content_len > SD_FILE_MAX_SIZE || request->content_len > UINT32_MAX)
    return send_error(request, "413 Payload Too Large",
                      "{\"error\":\"SD file transfers are limited to 8 MiB\"}");
  if (request->content_len > 0) {
    char content_type[64];
    static const char octet_stream[] = "application/octet-stream";
    size_t content_type_length =
        httpd_req_get_hdr_value_len(request, "Content-Type");
    bool valid_content_type = false;
    if (content_type_length < sizeof(content_type) &&
        httpd_req_get_hdr_value_str(request, "Content-Type", content_type,
                                    sizeof(content_type)) == ESP_OK &&
        strncasecmp(content_type, octet_stream, sizeof(octet_stream) - 1U) == 0) {
      size_t suffix = sizeof(octet_stream) - 1U;
      while (isspace((unsigned char)content_type[suffix]))
        suffix++;
      valid_content_type = content_type[suffix] == '\0' ||
                           content_type[suffix] == ';';
    }
    if (!valid_content_type)
      return send_error(request, "415 Unsupported Media Type",
                        "{\"error\":\"upload Content-Type must be application/octet-stream\"}");
  }

  sd_file_session_t session;
  esp_err_t err = session_begin(&session);
  if (err != ESP_OK)
    return session_failure(request, &session, err, 0, 0);
  sd_file_frame_t begin = {
    .operation = SD_FILE_OP_PUT_BEGIN,
    .sequence = 0,
    .offset = (uint32_t)request->content_len,
    .payload_length = (uint16_t)(path_length + 1U),
    .payload = {(uint8_t)overwrite},
  };
  memcpy(begin.payload + 1U, path, path_length);
  err = write_frame(&begin);
  sd_file_frame_t response;
  if (err == ESP_OK)
    err = expect_ack(&session, 0, begin.offset, 0, &response,
                     SD_FILE_SESSION_TIMEOUT_MS);

  uint8_t buffer[SD_FILE_PROTOCOL_MAX_PAYLOAD];
  size_t body_received = 0;
  uint32_t file_offset = 0;
  uint16_t sequence = 1;
  while (err == ESP_OK && body_received < request->content_len) {
    size_t count = 0;
    size_t capacity = request->content_len - body_received;
    if (capacity > sizeof(buffer))
      capacity = sizeof(buffer);
    err = receive_http_body(request, buffer, capacity, &count);
    if (err != ESP_OK)
      break;
    sd_file_frame_t data = {
      .operation = SD_FILE_OP_PUT_DATA,
      .sequence = sequence,
      .offset = file_offset,
      .payload_length = (uint16_t)count,
    };
    memcpy(data.payload, buffer, count);
    err = write_frame(&data);
    if (err == ESP_OK)
      err = expect_ack(&session, sequence, file_offset, 0, &response,
                       SD_FILE_SESSION_TIMEOUT_MS);
    if (err == ESP_OK) {
      body_received += count;
      file_offset += (uint32_t)count;
      sequence++;
    }
  }

  if (err == ESP_OK) {
    sd_file_frame_t end = {
      .operation = SD_FILE_OP_PUT_END,
      .sequence = sequence,
      .offset = file_offset,
      .payload_length = 0,
    };
    err = write_frame(&end);
    if (err == ESP_OK)
      err = expect_ack(&session, sequence, file_offset, 0, &response,
                       SD_FILE_SESSION_TIMEOUT_MS);
  }
  if (err != ESP_OK)
    return session_failure(request, &session, err, sequence, file_offset);

  err = session_end(&session, (uint16_t)(sequence + 1U), file_offset);
  if (err != ESP_OK)
    return send_error(request, "502 Bad Gateway",
                      "{\"error\":\"file transfer completed but SD session did not close cleanly\"}");
  cJSON *json = cJSON_CreateObject();
  if (json == NULL)
    return send_error(request, "500 Internal Server Error",
                      "{\"error\":\"out of memory\"}");
  cJSON_AddBoolToObject(json, "ok", true);
  cJSON_AddNumberToObject(json, "bytes", file_offset);
  cJSON_AddBoolToObject(json, "overwritten", overwrite);
  httpd_resp_set_status(request, overwrite ? "200 OK" : "201 Created");
  return send_json(request, json);
}