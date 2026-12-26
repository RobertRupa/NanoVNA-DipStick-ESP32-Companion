#include "../main/mcp_settings.h"

#include <stdio.h>
#include <string.h>

typedef struct {
  int result;
  unsigned int calls;
  mcp_settings_t saved;
} persist_context_t;

typedef struct {
  unsigned char next_byte;
  int result;
  unsigned int calls;
  char persisted_key[MCP_SETTINGS_BEARER_KEY_LENGTH + 1U];
} key_context_t;

static int fake_persist_settings(void *context,
                                 const mcp_settings_t *settings)
{
  persist_context_t *persist = context;
  persist->calls++;
  if (persist->result == 0)
    persist->saved = *settings;
  return persist->result;
}

static void fake_random(void *context, unsigned char *bytes, size_t length)
{
  key_context_t *key = context;
  key->calls++;
  for (size_t i = 0; i < length; i++)
    bytes[i] = key->next_byte++;
}

static int fake_persist_key(void *context, const char *key_value)
{
  key_context_t *key = context;
  key->calls++;
  if (key->result == 0)
    memcpy(key->persisted_key, key_value, sizeof(key->persisted_key));
  return key->result;
}

static bool same_settings(const mcp_settings_t *left,
                          const mcp_settings_t *right)
{
  return left->enabled == right->enabled &&
         left->key_configured == right->key_configured &&
         strcmp(left->allowed_origins, right->allowed_origins) == 0;
}

static bool key_is_hex(const char *key)
{
  if (strlen(key) != MCP_SETTINGS_BEARER_KEY_LENGTH)
    return false;
  for (size_t i = 0; i < MCP_SETTINGS_BEARER_KEY_LENGTH; i++) {
    if (!((key[i] >= '0' && key[i] <= '9') ||
          (key[i] >= 'a' && key[i] <= 'f')))
      return false;
  }
  return true;
}

int main(void)
{
  int failures = 0;
  mcp_settings_t current;
  mcp_settings_defaults(&current);
  if (current.enabled || current.key_configured ||
      current.allowed_origins[0] != '\0' || !mcp_settings_valid(&current)) {
    fputs("MCP defaults are incorrect\n", stderr);
    failures++;
  }
  if (!mcp_settings_origin_allowed(&current, NULL) ||
      !mcp_settings_origin_allowed(&current, "") ||
      mcp_settings_origin_allowed(&current, "http://localhost")) {
    fputs("empty allowed origins did not restrict browser Origins\n", stderr);
    failures++;
  }

  mcp_settings_t next = {.enabled = true,
                         .key_configured = true,
                         .allowed_origins =
                             "http://localhost:3000\nhttps://example.test"};
  if (!mcp_settings_valid(&next) ||
      !mcp_settings_origin_allowed(&next, "http://localhost:3000") ||
      !mcp_settings_origin_allowed(&next, "https://example.test") ||
      mcp_settings_origin_allowed(&next, "http://localhost:3001") ||
      mcp_settings_origin_allowed(&next, "https://example.test/")) {
    fputs("Origin list validation or exact matching failed\n", stderr);
    failures++;
  }

  const char *invalid_origins[] = {
    "*", "http://", "file://example.test", "https://example.test/path",
    "https://example.test:0", "https://example.test:65536",
    "https://bad host", "https://example.test,https://other.test",
  };
  for (size_t i = 0; i < sizeof(invalid_origins) / sizeof(invalid_origins[0]);
       i++) {
    mcp_settings_t invalid;
    mcp_settings_defaults(&invalid);
    snprintf(invalid.allowed_origins, sizeof(invalid.allowed_origins), "%s",
             invalid_origins[i]);
    if (mcp_settings_valid(&invalid)) {
      fputs("invalid Origin entry was accepted\n", stderr);
      failures++;
    }
  }

  persist_context_t persist = {0};
  if (mcp_settings_apply(&current, &next, fake_persist_settings, &persist) !=
          0 ||
      !same_settings(&current, &next) || !same_settings(&persist.saved, &next) ||
      persist.calls != 1) {
    fputs("valid MCP settings were not persisted and applied\n", stderr);
    failures++;
  }

  mcp_settings_t before_failure = current;
  next.enabled = false;
  persist.result = -7;
  if (mcp_settings_apply(&current, &next, fake_persist_settings, &persist) !=
          -7 ||
      !same_settings(&current, &before_failure) || persist.calls != 2) {
    fputs("failed settings persistence changed active MCP settings\n", stderr);
    failures++;
  }
  next.allowed_origins[0] = '*';
  if (mcp_settings_apply(&current, &next, fake_persist_settings, &persist) ==
          0 ||
      persist.calls != 2) {
    fputs("invalid settings were passed to persistence\n", stderr);
    failures++;
  }

  key_context_t key_context = {.next_byte = 0x10};
  char one_time_key[MCP_SETTINGS_BEARER_KEY_LENGTH + 1U];
  if (mcp_settings_generate_key(one_time_key, sizeof(one_time_key),
                                fake_random, fake_persist_key,
                                &key_context) != 0 ||
      !key_is_hex(one_time_key) ||
      strcmp(one_time_key, key_context.persisted_key) != 0 ||
      !mcp_settings_key_matches(one_time_key, key_context.persisted_key) ||
      mcp_settings_key_matches("not-a-bearer-key", key_context.persisted_key) ||
      key_context.calls != 2) {
    fputs("generated key was not persisted and returned once\n", stderr);
    failures++;
  }

  char rotated_key[MCP_SETTINGS_BEARER_KEY_LENGTH + 1U];
  if (mcp_settings_generate_key(rotated_key, sizeof(rotated_key), fake_random,
                                fake_persist_key, &key_context) != 0 ||
      !key_is_hex(rotated_key) || strcmp(rotated_key, one_time_key) == 0 ||
      !mcp_settings_key_matches(rotated_key, key_context.persisted_key) ||
      mcp_settings_key_matches(one_time_key, rotated_key)) {
    fputs("key rotation did not replace the prior Bearer key\n", stderr);
    failures++;
  }

  char failed_key[MCP_SETTINGS_BEARER_KEY_LENGTH + 1U] = "stale";
  key_context.result = -9;
  if (mcp_settings_generate_key(failed_key, sizeof(failed_key), fake_random,
                                fake_persist_key, &key_context) != -9 ||
      failed_key[0] != '\0') {
    fputs("key was exposed after persistence failed\n", stderr);
    failures++;
  }

  return failures == 0 ? 0 : 1;
}