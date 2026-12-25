#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "esp_http_server.h"

typedef struct {
  const char *uri;
  const char *mime_type;
  const unsigned char *data_start;
  const unsigned char *data_end;
} wiki_embedded_asset_t;

extern const wiki_embedded_asset_t wiki_assets[];
extern const size_t wiki_asset_count;

esp_err_t wiki_server_register(httpd_handle_t server);