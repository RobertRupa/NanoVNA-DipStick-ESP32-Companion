#pragma once

#include <stddef.h>
#include <stdint.h>

#define CAPTIVE_DNS_MAX_PACKET_SIZE 1232

size_t captive_dns_build_response(const uint8_t *query, size_t query_length,
                                  uint8_t *response,
                                  size_t response_capacity,
                                  const uint8_t portal_ipv4[4]);