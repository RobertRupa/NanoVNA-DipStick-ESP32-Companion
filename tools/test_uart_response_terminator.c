#include "../main/uart_response_terminator.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static uart_response_terminator_result_t feed_text(
    uart_response_terminator_t *terminator, const char *text,
    bool detect_dtapi_end)
{
  uart_response_terminator_result_t result = UART_RESPONSE_INCOMPLETE;
  for (const char *cursor = text; *cursor; cursor++) {
    result = uart_response_terminator_feed(terminator, (uint8_t)*cursor,
                                           detect_dtapi_end);
    if (result != UART_RESPONSE_INCOMPLETE)
      break;
  }
  return result;
}

static bool expect(bool condition, const char *message)
{
  if (condition)
    return true;
  fprintf(stderr, "%s\n", message);
  return false;
}

int main(void)
{
  uart_response_terminator_t terminator;
  uart_response_terminator_init(&terminator);
  bool passed = expect(feed_text(&terminator,
                                "DTAPI/1 CAPS\r\nN,DipStick\r\nEND\r\n",
                                true) == UART_RESPONSE_DTAPI_END,
                      "DTAPI END line did not terminate the response");

  uart_response_terminator_init(&terminator);
  passed &= expect(feed_text(&terminator, "A,description,END\r\n", true) ==
                       UART_RESPONSE_INCOMPLETE,
                   "END inside a CSV field terminated the response");
  passed &= expect(feed_text(&terminator, "ENDing\r\n", true) ==
                       UART_RESPONSE_INCOMPLETE,
                   "a longer line beginning with END terminated the response");

  uart_response_terminator_init(&terminator);
  passed &= expect(feed_text(&terminator, "END\n", false) ==
                       UART_RESPONSE_INCOMPLETE,
                   "non-DTAPI output used the DTAPI terminator");

  uart_response_terminator_init(&terminator);
  passed &= expect(feed_text(&terminator, "version\r\n1.2.52\r\nch> ",
                             false) == UART_RESPONSE_PROMPT,
                   "ordinary console output did not terminate on the shell prompt");

  uart_response_terminator_init(&terminator);
  passed &= expect(feed_text(&terminator, "ch> ", true) ==
                       UART_RESPONSE_PROMPT,
                   "silent DTAPI status did not terminate on the shell prompt");

  uart_response_terminator_init(&terminator);
  passed &= expect(feed_text(&terminator, "DTAPI/1 CAPS\r\nEND\r\nch> ",
                             true) == UART_RESPONSE_DTAPI_END,
                   "DTAPI response waited for a prompt after END");
  return passed ? 0 : 1;
}