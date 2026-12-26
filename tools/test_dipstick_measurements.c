#include "../main/dipstick_service.h"

#include <stdio.h>
#include <string.h>

typedef struct {
  const char *response;
  char command[64];
  uint32_t timeout_ms;
  unsigned calls;
} fake_transport_t;

static int fake_transport(void *context, const char *command, char *response,
                          size_t response_size, uint32_t timeout_ms)
{
  fake_transport_t *fake = context;
  size_t length = strlen(fake->response);
  if (length >= response_size)
    return DIPSTICK_ERR_OVERFLOW;
  snprintf(fake->command, sizeof(fake->command), "%s", command);
  fake->timeout_ms = timeout_ms;
  fake->calls++;
  memcpy(response, fake->response, length + 1);
  return DIPSTICK_OK;
}

static int expect(bool condition, const char *message)
{
  if (condition)
    return 0;
  fprintf(stderr, "%s\n", message);
  return 1;
}

int main(void)
{
  int failures = 0;
  fake_transport_t fake = {0};
  dipstick_service_init(fake_transport, &fake, 5000);

  fake.response =
    "dtapi chart loss 1000000 2000000 2\r\n"
    "DTAPI/1 LOSS\r\nT,loss\r\n"
    "P,0,1000000,-325\r\nP,1,2000000,-125\r\nEND\r\n";
  dipstick_chart_result_t chart;
  int status = dipstick_service_chart("loss", 1000000, 2000000, 2, &chart);
  failures += expect(status == DIPSTICK_OK && chart.point_count == 2 &&
                     chart.points[0].frequency_hz == 1000000 &&
                     chart.points[0].value_hundredths == -325 &&
                     strcmp(fake.command,
                            "dtapi chart loss 1000000 2000000 2") == 0 &&
                     fake.timeout_ms == 180000,
                     "S21 loss response or long timeout was not parsed correctly");

  fake.response =
    "DTAPI/1 FILTER\n"
    "F,2,-123,1500000,1800000,1200000,1700000\n"
    "P,0,1000000,-2400\nP,1,2000000,-500\nEND\n";
  dipstick_filter_result_t filter;
  status = dipstick_service_filter(1000000, 2000000, 2, &filter);
  failures += expect(status == DIPSTICK_OK && filter.filter_type == 2 &&
                     filter.peak_hundredths == -123 && filter.peak_hz == 1500000 &&
                     filter.notch_hz == 1800000 && filter.point_count == 2 &&
                     filter.points[1].value_hundredths == -500 &&
                     strcmp(fake.command, "dtapi filter 1000000 2000000 2") == 0 &&
                     fake.timeout_ms == 180000,
                     "filter response was not parsed correctly");

  fake.response =
    "DTAPI/1 CHOKE\n"
    "P,0,160m,1,-3500,1200\nP,1,80m,0,0,0\nEND\n";
  dipstick_choke_result_t choke;
  status = dipstick_service_choke(&choke);
  failures += expect(status == DIPSTICK_OK && choke.count == 2 &&
                     strcmp(choke.bands[0].name, "160m") == 0 &&
                     choke.bands[0].valid &&
                     choke.bands[0].blocking_hundredths == -3500 &&
                     choke.bands[0].impedance_ohms == 1200 &&
                     !choke.bands[1].valid && fake.timeout_ms == 180000,
                     "choke response was not parsed correctly");

  fake.response =
    "DTAPI/1 CHOKE\nP,0,80m,0,-1,50\nEND\n";
  status = dipstick_service_choke(&choke);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL,
                     "invalid choke readings with nonzero placeholders were accepted");

  fake.response =
    "DTAPI/1 LOSS\nT,loss\n"
    "P,0,2000000,-325\nP,1,1000000,-125\nEND\n";
  status = dipstick_service_chart("loss", 1000000, 2000000, 2, &chart);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL,
                     "out-of-order S21 samples were accepted");

  unsigned calls = fake.calls;
  status = dipstick_service_filter(1000000, 1000000, 2, &filter);
  failures += expect(status == DIPSTICK_ERR_INVALID && fake.calls == calls,
                     "invalid filter sweep reached the transport");
  return failures == 0 ? 0 : 1;
}