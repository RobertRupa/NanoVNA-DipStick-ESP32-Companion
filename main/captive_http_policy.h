#pragma once

#include <stdbool.h>

bool captive_http_should_redirect(bool access_point_active, const char *uri);