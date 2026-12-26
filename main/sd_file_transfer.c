#include "sd_file_transfer.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_log.h"
#include "sd_file_protocol.h"
#include "uart_bridge.h"

#define SD_FILE_SESSION_TIMEOUT_MS 2000U
#define SD_FILE_START_TIMEOUT_MS 5000U
#define SD_FILE_MAX_SIZE (8U * 1024U * 1024U)
#define SD_FILE_LIST_PAGE_SIZE 100U
#define SD_FILE_QUERY_MAX (SD_FILE_PROTOCOL_MAX_PATH * 3U + 1U)
#define SD_FILE_QUERY_STRING_MAX 512U

static const char *TAG = "sd_file_transfer";

typedef struct {
  bool active;
  bool locked;
  uint8_t nak_code;
  uint16_t response_sequence;
  uint32_t response_offset;
} sd_file_session_t;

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
                      "{\"error\":\"file exists; confirm overwrite to replace it\"}");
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

esp_err_t sd_file_download_handler(httpd_req_t *request)
{
  char path[SD_FILE_QUERY_MAX];
  size_t path_length;
  if (!query_path(request, path, &path_length, false))
    return send_error(request, "400 Bad Request",
                      "{\"error\":\"valid SD file path is required\"}");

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

  httpd_resp_set_type(request, "application/octet-stream");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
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
    ESP_LOGW(TAG, "SD file download failed at byte %u: %s",
             (unsigned)offset, esp_err_to_name(err));
    return ESP_FAIL;
  }
  err = session_end(&session, (uint16_t)(sequence + 1U), file_size);
  if (err != ESP_OK)
    return ESP_FAIL;
  return httpd_resp_send_chunk(request, NULL, 0);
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