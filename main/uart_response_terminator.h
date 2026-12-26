#ifndef UART_RESPONSE_TERMINATOR_H
#define UART_RESPONSE_TERMINATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
  UART_RESPONSE_INCOMPLETE = 0,
  UART_RESPONSE_PROMPT,
  UART_RESPONSE_DTAPI_END,
} uart_response_terminator_result_t;

typedef struct {
  size_t prompt_match;
  size_t line_length;
  bool line_matches_end;
} uart_response_terminator_t;

void uart_response_terminator_init(uart_response_terminator_t *terminator);
uart_response_terminator_result_t uart_response_terminator_feed(
    uart_response_terminator_t *terminator, uint8_t byte,
    bool detect_dtapi_end);

#endif