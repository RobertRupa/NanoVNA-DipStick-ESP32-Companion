#include "captive_portal.h"

#include <errno.h>
#include <string.h>

#include "captive_dns.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#define CAPTIVE_PORTAL_DNS_PORT 53
#define CAPTIVE_PORTAL_TASK_STACK 4096
#define CAPTIVE_PORTAL_STOP_BIT BIT0

static const char *TAG = "captive_portal";
static EventGroupHandle_t portal_events;
static SemaphoreHandle_t lifecycle_mutex;
static SemaphoreHandle_t task_stopped;
static TaskHandle_t portal_task;
static int dns_socket = -1;
static uint8_t dns_portal_ipv4[4];

static void dns_server_task(void *arg)
{
  (void)arg;
  uint8_t query[CAPTIVE_DNS_MAX_PACKET_SIZE];
  uint8_t response[CAPTIVE_DNS_MAX_PACKET_SIZE];

  while ((xEventGroupGetBits(portal_events) & CAPTIVE_PORTAL_STOP_BIT) == 0) {
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(dns_socket, &read_set);
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 250000};
    int ready = select(dns_socket + 1, &read_set, NULL, NULL, &timeout);
    if (ready == 0)
      continue;
    if (ready < 0) {
      if (errno == EINTR)
        continue;
      ESP_LOGW(TAG, "DNS socket select failed: errno=%d", errno);
      break;
    }

    struct sockaddr_in client;
    socklen_t client_length = sizeof(client);
    int received = recvfrom(dns_socket, query, sizeof(query), 0,
                            (struct sockaddr *)&client, &client_length);
    if (received <= 0)
      continue;

    size_t response_length = captive_dns_build_response(
        query, (size_t)received, response, sizeof(response), dns_portal_ipv4);
    if (response_length > 0)
      sendto(dns_socket, response, response_length, 0,
             (struct sockaddr *)&client, client_length);
  }

  close(dns_socket);
  dns_socket = -1;
  portal_task = NULL;
  xSemaphoreGive(task_stopped);
  vTaskDelete(NULL);
}

esp_err_t captive_portal_init(void)
{
  if (portal_events != NULL && lifecycle_mutex != NULL && task_stopped != NULL)
    return ESP_OK;

  portal_events = xEventGroupCreate();
  lifecycle_mutex = xSemaphoreCreateMutex();
  task_stopped = xSemaphoreCreateBinary();
  if (portal_events == NULL || lifecycle_mutex == NULL || task_stopped == NULL) {
    if (portal_events != NULL) vEventGroupDelete(portal_events);
    if (lifecycle_mutex != NULL) vSemaphoreDelete(lifecycle_mutex);
    if (task_stopped != NULL) vSemaphoreDelete(task_stopped);
    portal_events = NULL;
    lifecycle_mutex = NULL;
    task_stopped = NULL;
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

esp_err_t captive_portal_start(const uint8_t portal_ipv4[4])
{
  if (portal_ipv4 == NULL || lifecycle_mutex == NULL || task_stopped == NULL ||
      portal_events == NULL)
    return ESP_ERR_INVALID_ARG;
  if (xSemaphoreTake(lifecycle_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
    return ESP_ERR_TIMEOUT;
  if (portal_task != NULL) {
    xSemaphoreGive(lifecycle_mutex);
    return ESP_OK;
  }

  dns_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (dns_socket < 0) {
    xSemaphoreGive(lifecycle_mutex);
    return ESP_FAIL;
  }

  struct sockaddr_in address = {0};
  address.sin_family = AF_INET;
  address.sin_port = htons(CAPTIVE_PORTAL_DNS_PORT);
  memcpy(&address.sin_addr.s_addr, portal_ipv4, sizeof(address.sin_addr.s_addr));
  if (bind(dns_socket, (struct sockaddr *)&address, sizeof(address)) != 0) {
    ESP_LOGW(TAG, "Could not bind DNS responder: errno=%d", errno);
    close(dns_socket);
    dns_socket = -1;
    xSemaphoreGive(lifecycle_mutex);
    return ESP_FAIL;
  }

  memcpy(dns_portal_ipv4, portal_ipv4, sizeof(dns_portal_ipv4));
  xSemaphoreTake(task_stopped, 0);
  xEventGroupClearBits(portal_events, CAPTIVE_PORTAL_STOP_BIT);
  if (xTaskCreate(dns_server_task, "captive_dns", CAPTIVE_PORTAL_TASK_STACK,
                  NULL, 4, &portal_task) != pdPASS) {
    close(dns_socket);
    dns_socket = -1;
    portal_task = NULL;
    xSemaphoreGive(lifecycle_mutex);
    return ESP_ERR_NO_MEM;
  }

  ESP_LOGI(TAG, "Captive DNS responder listening on port %d",
           CAPTIVE_PORTAL_DNS_PORT);
  xSemaphoreGive(lifecycle_mutex);
  return ESP_OK;
}

void captive_portal_stop(void)
{
  if (lifecycle_mutex == NULL || portal_events == NULL || task_stopped == NULL)
    return;
  if (xSemaphoreTake(lifecycle_mutex, portMAX_DELAY) != pdTRUE)
    return;
  if (portal_task == NULL) {
    xSemaphoreGive(lifecycle_mutex);
    return;
  }

  xEventGroupSetBits(portal_events, CAPTIVE_PORTAL_STOP_BIT);
  if (xSemaphoreTake(task_stopped, pdMS_TO_TICKS(1000)) != pdTRUE)
    ESP_LOGW(TAG, "Timed out waiting for DNS responder to stop");
  xSemaphoreGive(lifecycle_mutex);
}