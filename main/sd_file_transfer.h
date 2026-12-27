#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

esp_err_t sd_file_list_handler(httpd_req_t *request);
esp_err_t sd_file_download_handler(httpd_req_t *request);
esp_err_t sd_app_catalog_handler(httpd_req_t *request);
esp_err_t sd_app_access_handler(httpd_req_t *request);
esp_err_t sd_app_resource_handler(httpd_req_t *request);
esp_err_t sd_file_upload_handler(httpd_req_t *request);
esp_err_t sd_file_delete_handler(httpd_req_t *request);
esp_err_t sd_file_mkdir_handler(httpd_req_t *request);