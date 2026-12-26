#include "uart_response_terminator.h"

static const char UART_PROMPT[] = "ch> ";
static const char DTAPI_END[] = "END";

void uart_response_terminator_init(uart_response_terminator_t *terminator)
{
  if (terminator == NULL)
    return;
  terminator->prompt_match = 0;
  terminator->line_length = 0;
  terminator->line_matches_end = true;
}

uart_response_terminator_result_t uart_response_terminator_feed(
    uart_response_terminator_t *terminator, uint8_t byte,
    bool detect_dtapi_end)
{
  if (terminator == NULL)
    return UART_RESPONSE_INCOMPLETE;

  const size_t prompt_length = sizeof(UART_PROMPT) - 1;
  if (byte == (uint8_t)UART_PROMPT[terminator->prompt_match]) {
    terminator->prompt_match++;
  } else {
    terminator->prompt_match = byte == (uint8_t)UART_PROMPT[0] ? 1 : 0;
  }
  if (terminator->prompt_match == prompt_length) {
    terminator->prompt_match = 0;
    return UART_RESPONSE_PROMPT;
  }

  if (byte == '\r' || byte == '\n') {
    bool is_end = detect_dtapi_end && terminator->line_matches_end &&
                  terminator->line_length == sizeof(DTAPI_END) - 1;
    terminator->line_length = 0;
    terminator->line_matches_end = true;
    return is_end ? UART_RESPONSE_DTAPI_END : UART_RESPONSE_INCOMPLETE;
  }

  if (terminator->line_length < sizeof(DTAPI_END) - 1) {
    if (byte != (uint8_t)DTAPI_END[terminator->line_length])
      terminator->line_matches_end = false;
  } else {
    terminator->line_matches_end = false;
  }
  if (terminator->line_length < sizeof(DTAPI_END))
    terminator->line_length++;
  return UART_RESPONSE_INCOMPLETE;
}