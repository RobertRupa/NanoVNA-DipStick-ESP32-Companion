#include "wiki_server.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define ROUTE_CAPACITY 8

static httpd_uri_t registered_routes[ROUTE_CAPACITY];
static size_t registered_route_count;

static const unsigned char index_data[] = "<html>offline wiki</html>";
static const unsigned char css_data[] = "body{color:black}";
static const unsigned char js_data[] = "window.wiki=true;";
static const unsigned char json_data[] = "{\"topics\":[]}";
static const unsigned char svg_data[] = "<svg></svg>";
static const unsigned char png_data[] = {0x89, 'P', 'N', 'G', 0x00, 0xff, 0x00};
static const unsigned char jpeg_data[] = {0xff, 0xd8, 0xff, 0x00, 0x01, 0xff, 0xd9};

const wiki_embedded_asset_t wiki_assets[] = {
  {"/wiki", "text/html", index_data, index_data + sizeof(index_data) - 1},
  {"/wiki/assets/css/style.css", "text/css", css_data,
   css_data + sizeof(css_data) - 1},
  {"/wiki/assets/js/wiki.js", "application/javascript", js_data,
   js_data + sizeof(js_data) - 1},
  {"/wiki/topics/catalog.json", "application/json", json_data,
   json_data + sizeof(json_data) - 1},
  {"/wiki/assets/media/test.svg", "image/svg+xml", svg_data,
   svg_data + sizeof(svg_data) - 1},
  {"/wiki/assets/media/test.png", "image/png", png_data,
   png_data + sizeof(png_data)},
  {"/wiki/assets/media/test.jpg", "image/jpeg", jpeg_data,
   jpeg_data + sizeof(jpeg_data)},
};
const size_t wiki_asset_count = sizeof(wiki_assets) / sizeof(wiki_assets[0]);

esp_err_t httpd_register_uri_handler(httpd_handle_t server,
                                     const httpd_uri_t *handler)
{
  (void)server;
  if (registered_route_count >= ROUTE_CAPACITY)
    return ESP_FAIL;
  registered_routes[registered_route_count++] = *handler;
  return ESP_OK;
}

esp_err_t httpd_resp_send_err(httpd_req_t *request, int status,
                              const char *message)
{
  request->status = status;
  request->body_length = strlen(message);
  memcpy(request->body, message, request->body_length + 1);
  return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t *request, const char *type)
{
  request->content_type = type;
  return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *name,
                             const char *value)
{
  if (strcmp(name, "Cache-Control") == 0)
    request->cache_control = value;
  return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *request, const char *data,
                          ssize_t length)
{
  if (length < 0 || (size_t)length >= sizeof(request->body))
    return ESP_FAIL;
  request->status = 200;
  request->body_length = (size_t)length;
  if (length > 0)
    memcpy(request->body, data, (size_t)length);
  request->body[length] = '\0';
  return ESP_OK;
}

static esp_err_t api_handler(httpd_req_t *request)
{
  request->status = 202;
  return ESP_OK;
}

static esp_err_t catchall_handler(httpd_req_t *request)
{
  request->status = 418;
  return ESP_OK;
}

static bool route_matches(const char *pattern, const char *uri)
{
  size_t uri_length = strcspn(uri, "?");
  size_t pattern_length = strlen(pattern);
  if (pattern_length > 0 && pattern[pattern_length - 1] == '*') {
    size_t prefix_length = pattern_length - 1;
    return uri_length >= prefix_length &&
           strncmp(pattern, uri, prefix_length) == 0;
  }
  return uri_length == pattern_length && strncmp(pattern, uri, uri_length) == 0;
}

static esp_err_t dispatch(httpd_req_t *request)
{
  for (size_t i = 0; i < registered_route_count; i++) {
    if (registered_routes[i].method == HTTP_GET &&
        route_matches(registered_routes[i].uri, request->uri))
      return registered_routes[i].handler(request);
  }
  return ESP_FAIL;
}

static int check_response(const char *uri, int status,
                          const char *content_type, const char *body)
{
  httpd_req_t request = {.uri = uri};
  esp_err_t result = dispatch(&request);
  if (result != ESP_OK || request.status != status ||
      (content_type != NULL &&
       (request.content_type == NULL || strcmp(request.content_type, content_type) != 0)) ||
      (body != NULL && (strcmp(request.body, body) != 0 ||
                        request.body_length != strlen(body)))) {
    fprintf(stderr, "unexpected response for %s: result=%d status=%d type=%s body=%s\n",
            uri, result, request.status,
            request.content_type ? request.content_type : "(unset)", request.body);
    return 1;
  }
  if (status == 200 &&
      (request.cache_control == NULL || strcmp(request.cache_control, "no-store") != 0)) {
    fprintf(stderr, "missing no-store cache policy for %s\n", uri);
    return 1;
  }
  return 0;
}

static int check_binary_response(const char *uri, const char *content_type,
                                 const unsigned char *body, size_t body_length)
{
  httpd_req_t request = {.uri = uri};
  esp_err_t result = dispatch(&request);
  if (result != ESP_OK || request.status != 200 ||
      request.content_type == NULL || strcmp(request.content_type, content_type) != 0 ||
      request.body_length != body_length ||
      memcmp(request.body, body, body_length) != 0 ||
      request.cache_control == NULL || strcmp(request.cache_control, "no-store") != 0) {
    fprintf(stderr, "unexpected binary response for %s: result=%d status=%d type=%s length=%zu\n",
            uri, result, request.status,
            request.content_type ? request.content_type : "(unset)", request.body_length);
    return 1;
  }
  return 0;
}

int main(void)
{
  int failures = 0;
  int server_context = 1;
  if (wiki_server_register(&server_context) != ESP_OK || registered_route_count != 2) {
    fputs("wiki routes did not register as an exact and wildcard pair\n", stderr);
    return 1;
  }

  const httpd_uri_t api_route = {
    .uri = "/api/v1/status", .method = HTTP_GET, .handler = api_handler,
  };
  const httpd_uri_t catchall_route = {
    .uri = "/*", .method = HTTP_GET, .handler = catchall_handler,
  };
  if (httpd_register_uri_handler(&server_context, &api_route) != ESP_OK ||
      httpd_register_uri_handler(&server_context, &catchall_route) != ESP_OK) {
    fputs("API or catch-all route did not register after wiki routes\n", stderr);
    return 1;
  }

  failures += check_response("/wiki", 200, "text/html; charset=utf-8",
                             (const char *)index_data);
  failures += check_response("/wiki/?refresh=1", 200, "text/html; charset=utf-8",
                             (const char *)index_data);
  failures += check_response("/wiki/assets/css/style.css", 200,
                             "text/css; charset=utf-8", (const char *)css_data);
  failures += check_response("/wiki/assets/js/wiki.js", 200,
                             "application/javascript; charset=utf-8", (const char *)js_data);
  failures += check_response("/wiki/topics/catalog.json", 200,
                             "application/json; charset=utf-8", (const char *)json_data);
  failures += check_response("/wiki/assets/media/test.svg", 200,
                             "image/svg+xml; charset=utf-8", (const char *)svg_data);
  failures += check_binary_response("/wiki/assets/media/test.png", "image/png",
                                    png_data, sizeof(png_data));
  failures += check_binary_response("/wiki/assets/media/test.jpg", "image/jpeg",
                                    jpeg_data, sizeof(jpeg_data));
  failures += check_response("/wiki/unknown", HTTPD_404_NOT_FOUND, NULL,
                             "wiki resource not found");
  failures += check_response("/wiki/../secret", HTTPD_404_NOT_FOUND, NULL,
                             "wiki resource not found");
  failures += check_response("/wiki/%2e%2e/secret", HTTPD_404_NOT_FOUND, NULL,
                             "wiki resource not found");

  httpd_req_t api_request = {.uri = "/api/v1/status"};
  if (dispatch(&api_request) != ESP_OK || api_request.status != 202) {
    fputs("wiki wildcard intercepted the API route\n", stderr);
    failures++;
  }
  httpd_req_t other_request = {.uri = "/other"};
  if (dispatch(&other_request) != ESP_OK || other_request.status != 418) {
    fputs("wiki wildcard intercepted the catch-all route\n", stderr);
    failures++;
  }
  return failures == 0 ? 0 : 1;
}