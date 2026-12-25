#pragma once

#include <stddef.h>
#include <sys/types.h>

#include "esp_err.h"

typedef enum {
  HTTP_GET,
  HTTP_HEAD,
} httpd_method_t;

typedef struct httpd_req {
  const char *uri;
  int status;
  const char *content_type;
  const char *cache_control;
  char body[128];
  size_t body_length;
} httpd_req_t;

typedef esp_err_t (*httpd_uri_func)(httpd_req_t *request);

typedef struct {
  const char *uri;
  httpd_method_t method;
  httpd_uri_func handler;
} httpd_uri_t;

typedef void *httpd_handle_t;

#define HTTPD_404_NOT_FOUND 404

esp_err_t httpd_register_uri_handler(httpd_handle_t server,
                                     const httpd_uri_t *handler);
esp_err_t httpd_resp_send_err(httpd_req_t *request, int status,
                              const char *message);
esp_err_t httpd_resp_set_type(httpd_req_t *request, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *name,
                             const char *value);
esp_err_t httpd_resp_send(httpd_req_t *request, const char *data,
                          ssize_t length);