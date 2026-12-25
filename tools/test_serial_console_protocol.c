#include "../main/serial_console_protocol.h"

#include <stdio.h>
#include <string.h>

typedef struct {
  char source;
  char output[128];
  size_t length;
  unsigned int lines;
  unsigned int invalid_lines;
} route_context_t;

typedef struct {
  char output[1024];
  size_t length;
  size_t maximum_chunk;
  unsigned int writes;
} write_context_t;

static bool record_line(void *context, const char *line, bool invalid)
{
  route_context_t *route = context;
  int written = snprintf(route->output + route->length,
                         sizeof(route->output) - route->length,
                         "%c:%s:%u;", route->source, line,
                         invalid ? 1U : 0U);
  if (written < 0 || (size_t)written >= sizeof(route->output) - route->length)
    return false;
  route->length += (size_t)written;
  route->lines++;
  if (invalid)
    route->invalid_lines++;
  return true;
}

static bool record_chunk(void *context, const char *data, size_t length)
{
  write_context_t *write = context;
  if (length > write->maximum_chunk ||
      length > sizeof(write->output) - write->length)
    return false;
  memcpy(write->output + write->length, data, length);
  write->length += length;
  write->writes++;
  return true;
}

int main(void)
{
  int failures = 0;
  serial_console_line_state_t usb = {0};
  serial_console_line_state_t tcp = {0};
  route_context_t usb_route = {.source = 'U'};
  route_context_t tcp_route = {.source = 'T'};
  const uint8_t usb_first[] = "dtapi ";
  const uint8_t tcp_first[] = "version\r";
  const uint8_t usb_second[] = "config\r\n";

  if (!serial_console_line_feed(&usb, usb_first, sizeof(usb_first) - 1,
                                record_line, &usb_route) ||
      !serial_console_line_feed(&tcp, tcp_first, sizeof(tcp_first) - 1,
                                record_line, &tcp_route) ||
      !serial_console_line_feed(&usb, usb_second, sizeof(usb_second) - 1,
                                record_line, &usb_route) ||
      strcmp(usb_route.output, "U:dtapi config:0;") != 0 ||
      strcmp(tcp_route.output, "T:version:0;") != 0 ||
      usb_route.lines != 1 || tcp_route.lines != 1) {
    fputs("interleaved terminal lines were not routed independently\n", stderr);
    failures++;
  }

  uint8_t invalid_line[SERIAL_CONSOLE_PROTOCOL_LINE_SIZE + 1];
  memset(invalid_line, 'x', sizeof(invalid_line) - 1);
  invalid_line[sizeof(invalid_line) - 1] = '\n';
  if (!serial_console_line_feed(&tcp, invalid_line, sizeof(invalid_line),
                                record_line, &tcp_route) ||
      tcp_route.invalid_lines != 1) {
    fputs("overlong terminal command was not rejected\n", stderr);
    failures++;
  }

  const char *token = NULL;
  if (!serial_console_parse_auth_line(
          "AUTH 0123456789abcdef0123456789abcdef", &token) ||
      strcmp(token, "0123456789abcdef0123456789abcdef") != 0 ||
      serial_console_parse_auth_line("AUTH short", &token) ||
      serial_console_parse_auth_line("0123456789abcdef0123456789abcdef",
                                     &token)) {
    fputs("TCP authentication line parsing is incorrect\n", stderr);
    failures++;
  }

  char long_response[sizeof(((write_context_t *)0)->output)];
  for (size_t i = 0; i < sizeof(long_response); i++)
    long_response[i] = (char)(' ' + i % 95);
  write_context_t write = {.maximum_chunk = SERIAL_CONSOLE_WRITE_CHUNK_SIZE};
  if (!serial_console_write_chunked(long_response, sizeof(long_response),
                                    record_chunk, &write) ||
      write.length != sizeof(long_response) || write.writes <= 1 ||
      memcmp(write.output, long_response, sizeof(long_response)) != 0) {
    fputs("long USB console response was not sent in complete chunks\n", stderr);
    failures++;
  }

  return failures == 0 ? 0 : 1;
}