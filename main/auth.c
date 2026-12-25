#include "auth.h"

#include <string.h>

#include "esp_random.h"
#include "nvs.h"
#include "psa/crypto.h"

#define USERNAME_MAX_LENGTH 32
#define PASSWORD_MIN_LENGTH 8
#define PASSWORD_MAX_LENGTH 63
#define PASSWORD_SALT_LENGTH 16
#define PASSWORD_HASH_LENGTH 32
#define PASSWORD_HASH_ITERATIONS 10000
#define TOKEN_BYTES (DIPSTICK_AUTH_TOKEN_LENGTH / 2)

static char current_username[USERNAME_MAX_LENGTH + 1];
static unsigned char current_salt[PASSWORD_SALT_LENGTH];
static unsigned char current_password_hash[PASSWORD_HASH_LENGTH];
static char current_token[DIPSTICK_AUTH_TOKEN_LENGTH + 1];
static bool credentials_are_default;
static bool initialized;

static bool username_valid(const char *username)
{
  if (username == NULL)
    return false;
  size_t length = strlen(username);
  if (length == 0 || length > USERNAME_MAX_LENGTH)
    return false;
  for (size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char)username[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
      return false;
  }
  return true;
}

static bool password_valid(const char *password)
{
  if (password == NULL)
    return false;
  size_t length = strlen(password);
  if (length < PASSWORD_MIN_LENGTH || length > PASSWORD_MAX_LENGTH)
    return false;
  for (size_t i = 0; i < length; i++) {
    unsigned char c = (unsigned char)password[i];
    if (c < 0x20 || c > 0x7e)
      return false;
  }
  return true;
}

static esp_err_t hash_password(const char *password,
                               const unsigned char salt[PASSWORD_SALT_LENGTH],
                               unsigned char hash[PASSWORD_HASH_LENGTH])
{
  psa_key_derivation_operation_t operation = PSA_KEY_DERIVATION_OPERATION_INIT;
  psa_status_t status = psa_key_derivation_setup(
      &operation, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256));
  if (status == PSA_SUCCESS)
    status = psa_key_derivation_input_integer(
        &operation, PSA_KEY_DERIVATION_INPUT_COST,
        PASSWORD_HASH_ITERATIONS);
  if (status == PSA_SUCCESS)
    status = psa_key_derivation_input_bytes(
        &operation, PSA_KEY_DERIVATION_INPUT_SALT, salt,
        PASSWORD_SALT_LENGTH);
  if (status == PSA_SUCCESS)
    status = psa_key_derivation_input_bytes(
        &operation, PSA_KEY_DERIVATION_INPUT_PASSWORD,
        (const unsigned char *)password, strlen(password));
  if (status == PSA_SUCCESS)
    status = psa_key_derivation_output_bytes(&operation, hash,
                                             PASSWORD_HASH_LENGTH);
  psa_key_derivation_abort(&operation);
  return status == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
}

static void make_token(char token[DIPSTICK_AUTH_TOKEN_LENGTH + 1])
{
  static const char hex[] = "0123456789abcdef";
  unsigned char random_bytes[TOKEN_BYTES];
  esp_fill_random(random_bytes, sizeof(random_bytes));
  for (size_t i = 0; i < sizeof(random_bytes); i++) {
    token[i * 2] = hex[random_bytes[i] >> 4];
    token[i * 2 + 1] = hex[random_bytes[i] & 0x0f];
  }
  token[DIPSTICK_AUTH_TOKEN_LENGTH] = '\0';
}

static bool constant_time_equal(const unsigned char *left,
                                const unsigned char *right, size_t length)
{
  unsigned char difference = 0;
  for (size_t i = 0; i < length; i++)
    difference |= left[i] ^ right[i];
  return difference == 0;
}

esp_err_t dipstick_auth_init(void)
{
  if (psa_crypto_init() != PSA_SUCCESS)
    return ESP_FAIL;
  if (!username_valid(CONFIG_DIPSTICK_LOGIN) ||
      !password_valid(CONFIG_DIPSTICK_PASSWORD))
    return ESP_ERR_INVALID_ARG;

  nvs_handle_t nvs;
  esp_err_t err = nvs_open("dip_auth", NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;

  size_t username_size = sizeof(current_username);
  err = nvs_get_str(nvs, "username", current_username, &username_size);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    strlcpy(current_username, CONFIG_DIPSTICK_LOGIN, sizeof(current_username));
    esp_fill_random(current_salt, sizeof(current_salt));
    err = hash_password(CONFIG_DIPSTICK_PASSWORD, current_salt,
                        current_password_hash);
    credentials_are_default = true;
  } else if (err == ESP_OK) {
    size_t salt_size = sizeof(current_salt);
    size_t hash_size = sizeof(current_password_hash);
    err = nvs_get_blob(nvs, "salt", current_salt, &salt_size);
    if (err == ESP_OK)
      err = nvs_get_blob(nvs, "pass_hash", current_password_hash, &hash_size);
    if (err == ESP_OK &&
        (username_size > sizeof(current_username) ||
         salt_size != sizeof(current_salt) ||
         hash_size != sizeof(current_password_hash) ||
         !username_valid(current_username)))
      err = ESP_ERR_INVALID_STATE;
    credentials_are_default = false;
  }
  nvs_close(nvs);
  if (err != ESP_OK)
    return err;

  make_token(current_token);
  initialized = true;
  return ESP_OK;
}

bool dipstick_auth_login(const char *username, const char *password,
                         char *token, size_t token_size)
{
  if (!initialized || !username_valid(username) || !password_valid(password) ||
      token == NULL || token_size <= DIPSTICK_AUTH_TOKEN_LENGTH ||
      strcmp(username, current_username) != 0)
    return false;

  unsigned char candidate_hash[PASSWORD_HASH_LENGTH];
  if (hash_password(password, current_salt, candidate_hash) != ESP_OK ||
      !constant_time_equal(candidate_hash, current_password_hash,
                           sizeof(candidate_hash)))
    return false;

  make_token(current_token);
  memcpy(token, current_token, sizeof(current_token));
  return true;
}

bool dipstick_auth_token_valid(const char *token)
{
  if (!initialized || token == NULL ||
      strlen(token) != DIPSTICK_AUTH_TOKEN_LENGTH)
    return false;
  return constant_time_equal((const unsigned char *)token,
                             (const unsigned char *)current_token,
                             DIPSTICK_AUTH_TOKEN_LENGTH);
}

esp_err_t dipstick_auth_logout(void)
{
  if (!initialized)
    return ESP_ERR_INVALID_STATE;
  make_token(current_token);
  return ESP_OK;
}

bool dipstick_auth_credentials_default(void)
{
  return credentials_are_default;
}

esp_err_t dipstick_auth_change_credentials(const char *username,
                                           const char *password,
                                           char *token, size_t token_size)
{
  if (!initialized || !username_valid(username) || !password_valid(password) ||
      token == NULL || token_size <= DIPSTICK_AUTH_TOKEN_LENGTH)
    return ESP_ERR_INVALID_ARG;

  unsigned char salt[PASSWORD_SALT_LENGTH];
  unsigned char password_hash[PASSWORD_HASH_LENGTH];
  char next_token[DIPSTICK_AUTH_TOKEN_LENGTH + 1];
  esp_fill_random(salt, sizeof(salt));
  esp_err_t err = hash_password(password, salt, password_hash);
  if (err != ESP_OK)
    return err;
  make_token(next_token);

  nvs_handle_t nvs;
  err = nvs_open("dip_auth", NVS_READWRITE, &nvs);
  if (err != ESP_OK)
    return err;
  err = nvs_set_str(nvs, "username", username);
  if (err == ESP_OK)
    err = nvs_set_blob(nvs, "salt", salt, sizeof(salt));
  if (err == ESP_OK)
    err = nvs_set_blob(nvs, "pass_hash", password_hash, sizeof(password_hash));
  if (err == ESP_OK)
    err = nvs_commit(nvs);
  nvs_close(nvs);
  if (err != ESP_OK)
    return err;

  strlcpy(current_username, username, sizeof(current_username));
  memcpy(current_salt, salt, sizeof(current_salt));
  memcpy(current_password_hash, password_hash, sizeof(current_password_hash));
  memcpy(current_token, next_token, sizeof(current_token));
  memcpy(token, current_token, sizeof(current_token));
  credentials_are_default = false;
  return ESP_OK;
}