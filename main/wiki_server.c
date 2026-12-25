#include "wiki_server.h"

#include <stdint.h>
#include <string.h>
#include <sys/types.h>

static const wiki_embedded_asset_t *find_asset(const char *request_uri)
{
  size_t path_length = strcspn(request_uri, "?");
  if (path_length == sizeof("/wiki/") - 1 &&
      memcmp(request_uri, "/wiki/", path_length) == 0) {
    request_uri = "/wiki";
    path_length = sizeof("/wiki") - 1;
  }

  for (size_t i = 0; i < wiki_asset_count; i++) {
    if (strlen(wiki_assets[i].uri) == path_length &&
        memcmp(request_uri, wiki_assets[i].uri, path_length) == 0)
      return &wiki_assets[i];
  }
  return NULL;
}

static const char *content_type(const wiki_embedded_asset_t *asset)
{
  if (strcmp(asset->mime_type, "text/html") == 0)
    return "text/html; charset=utf-8";
  if (strcmp(asset->mime_type, "text/css") == 0)
    return "text/css; charset=utf-8";
  if (strcmp(asset->mime_type, "application/javascript") == 0)
    return "application/javascript; charset=utf-8";
  if (strcmp(asset->mime_type, "application/json") == 0)
    return "application/json; charset=utf-8";
  if (strcmp(asset->mime_type, "image/svg+xml") == 0)
    return "image/svg+xml; charset=utf-8";
  return asset->mime_type;
}

static esp_err_t wiki_asset_handler(httpd_req_t *request)
{
  const wiki_embedded_asset_t *asset = find_asset(request->uri);
  if (asset == NULL)
    return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND,
                               "wiki resource not found");

  httpd_resp_set_type(request, content_type(asset));
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  size_t content_length = (size_t)((uintptr_t)asset->data_end -
                                   (uintptr_t)asset->data_start);
  if (content_length > 0 && asset->data_start[content_length - 1] == '\0')
    content_length--;
  return httpd_resp_send(request, (const char *)asset->data_start,
                         (ssize_t)content_length);
}

esp_err_t wiki_server_register(httpd_handle_t server)
{
  const httpd_uri_t routes[] = {
    {.uri = "/wiki", .method = HTTP_GET, .handler = wiki_asset_handler},
    {.uri = "/wiki/*", .method = HTTP_GET, .handler = wiki_asset_handler},
  };

  for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
    esp_err_t err = httpd_register_uri_handler(server, &routes[i]);
    if (err != ESP_OK)
      return err;
  }
  return ESP_OK;
}