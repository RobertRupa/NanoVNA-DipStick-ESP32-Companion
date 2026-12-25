#include "captive_dns.h"

#include <stdbool.h>
#include <string.h>

#define DNS_HEADER_LENGTH 12
#define DNS_ANSWER_LENGTH 16
#define DNS_FLAG_QR 0x8000
#define DNS_FLAG_OPCODE 0x7800
#define DNS_FLAG_RD 0x0100
#define DNS_FLAG_RESPONSE 0x8400
#define DNS_TYPE_A 1
#define DNS_CLASS_IN 1

static uint16_t read_u16(const uint8_t *bytes)
{
  return (uint16_t)((uint16_t)bytes[0] << 8 | bytes[1]);
}

static void write_u16(uint8_t *bytes, uint16_t value)
{
  bytes[0] = (uint8_t)(value >> 8);
  bytes[1] = (uint8_t)value;
}

size_t captive_dns_build_response(const uint8_t *query, size_t query_length,
                                  uint8_t *response,
                                  size_t response_capacity,
                                  const uint8_t portal_ipv4[4])
{
  if (query == NULL || response == NULL || portal_ipv4 == NULL ||
      query_length < DNS_HEADER_LENGTH ||
      response_capacity < DNS_HEADER_LENGTH)
    return 0;

  uint16_t query_flags = read_u16(query + 2);
  if ((query_flags & (DNS_FLAG_QR | DNS_FLAG_OPCODE)) != 0 ||
      read_u16(query + 4) != 1)
    return 0;

  size_t offset = DNS_HEADER_LENGTH;
  size_t encoded_name_length = 0;
  while (true) {
    if (offset >= query_length)
      return 0;
    uint8_t label_length = query[offset++];
    if ((label_length & 0xc0) != 0)
      return 0;
    if (label_length == 0) {
      if (encoded_name_length + 1 > 255)
        return 0;
      break;
    }
    if (label_length > 63 || label_length > query_length - offset)
      return 0;
    encoded_name_length += (size_t)label_length + 1;
    if (encoded_name_length > 255)
      return 0;
    offset += label_length;
  }
  if (query_length - offset < 4)
    return 0;

  uint16_t query_type = read_u16(query + offset);
  uint16_t query_class = read_u16(query + offset + 2);
  size_t question_end = offset + 4;
  bool answer_with_portal_ip =
      query_type == DNS_TYPE_A && query_class == DNS_CLASS_IN;
  size_t response_length = question_end +
                           (answer_with_portal_ip ? DNS_ANSWER_LENGTH : 0);
  if (response_capacity < response_length)
    return 0;

  memcpy(response, query, question_end);
  write_u16(response + 2,
            DNS_FLAG_RESPONSE | (query_flags & DNS_FLAG_RD));
  write_u16(response + 6, answer_with_portal_ip ? 1 : 0);
  write_u16(response + 8, 0);
  write_u16(response + 10, 0);

  if (answer_with_portal_ip) {
    size_t answer_offset = question_end;
    response[answer_offset] = 0xc0;
    response[answer_offset + 1] = 0x0c;
    write_u16(response + answer_offset + 2, DNS_TYPE_A);
    write_u16(response + answer_offset + 4, DNS_CLASS_IN);
    response[answer_offset + 6] = 0;
    response[answer_offset + 7] = 0;
    response[answer_offset + 8] = 0;
    response[answer_offset + 9] = 30;
    write_u16(response + answer_offset + 10, 4);
    memcpy(response + answer_offset + 12, portal_ipv4, 4);
  }

  return response_length;
}