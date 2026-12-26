#pragma once

#include <stdbool.h>
#include <stddef.h>

#define MCP_SETTINGS_ALLOWED_ORIGINS_MAX 512U
#define MCP_SETTINGS_BEARER_KEY_LENGTH 64U

typedef struct {
  bool enabled;
  bool key_configured;
  char allowed_origins[MCP_SETTINGS_ALLOWED_ORIGINS_MAX + 1U];
} mcp_settings_t;

typedef int (*mcp_settings_persist_fn)(void *context,
                                       const mcp_settings_t *settings);
typedef void (*mcp_settings_random_fn)(void *context, unsigned char *bytes,
                                       size_t length);
typedef int (*mcp_settings_key_persist_fn)(void *context, const char *key);

void mcp_settings_defaults(mcp_settings_t *settings);
bool mcp_settings_valid(const mcp_settings_t *settings);
int mcp_settings_apply(mcp_settings_t *current,
                       const mcp_settings_t *next,
                       mcp_settings_persist_fn persist, void *context);
bool mcp_settings_origin_allowed(const mcp_settings_t *settings,
                                 const char *origin);
int mcp_settings_generate_key(char *one_time_key, size_t key_size,
                              mcp_settings_random_fn random_bytes,
                              mcp_settings_key_persist_fn persist,
                              void *context);
bool mcp_settings_key_matches(const char *candidate, const char *stored_key);

int mcp_settings_init(void);
int mcp_settings_get(mcp_settings_t *settings);
int mcp_settings_set(const mcp_settings_t *settings);
int mcp_settings_rotate_key(char *one_time_key, size_t key_size);
bool mcp_settings_authorize_key(const char *candidate);