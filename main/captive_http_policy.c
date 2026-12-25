#include "captive_http_policy.h"

#include <string.h>

bool captive_http_should_redirect(bool access_point_active, const char *uri)
{
  if (!access_point_active || uri == NULL)
    return false;

  if (strncmp(uri, "/api", sizeof("/api") - 1) == 0) {
    char next = uri[sizeof("/api") - 1];
    if (next == '\0' || next == '/' || next == '?')
      return false;
  }
  return true;
}