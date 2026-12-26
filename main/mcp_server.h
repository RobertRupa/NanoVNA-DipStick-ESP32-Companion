#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "dipstick_service.h"

#define MCP_SERVER_PROTOCOL_VERSION "2025-11-25"
#define MCP_SERVER_MAX_BODY_SIZE 4096U

typedef struct {
  bool (*try_h4_lock)(void *context);
  void (*unlock_h4)(void *context);
  bool (*get_capabilities)(void *context,
                           dipstick_capabilities_t *capabilities);
  void (*set_capabilities)(void *context,
                           const dipstick_capabilities_t *capabilities);
  void *context;
} mcp_server_backend_t;

typedef enum {
  MCP_SERVER_RESPONSE = 0,
  MCP_SERVER_NOTIFICATION = 1,
  MCP_SERVER_PARSE_ERROR = 2,
  MCP_SERVER_BAD_VERSION = 3,
  MCP_SERVER_UNSUPPORTED_NOTIFICATION = 4,
} mcp_server_result_t;

void mcp_server_init(const mcp_server_backend_t *backend);
mcp_server_result_t mcp_server_process_json(
    const char *body, size_t body_length, const char *protocol_version,
    const mcp_server_backend_t *backend, char **response);

#ifndef MCP_SERVER_HOST_TEST
#include "esp_http_server.h"
esp_err_t mcp_server_handle_http(httpd_req_t *request);
#endif