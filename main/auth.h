#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#define DIPSTICK_AUTH_TOKEN_LENGTH 32

esp_err_t dipstick_auth_init(void);
bool dipstick_auth_login(const char *username, const char *password,
                         char *token, size_t token_size);
bool dipstick_auth_token_valid(const char *token);
esp_err_t dipstick_auth_logout(void);
bool dipstick_auth_credentials_default(void);
esp_err_t dipstick_auth_change_credentials(const char *username,
                                           const char *password,
                                           char *token, size_t token_size);