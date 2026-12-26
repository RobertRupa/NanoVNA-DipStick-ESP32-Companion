#include "../main/dipstick_service.h"

#include <stdio.h>
#include <string.h>

static const char *test_response;
static const char *test_command;

static int fake_transport(void *context, const char *command, char *response,
                          size_t response_size, uint32_t timeout_ms)
{
  (void)context;
  if (strcmp(command, test_command) != 0 || timeout_ms < 30000 ||
      strlen(test_response) >= response_size)
    return DIPSTICK_ERR_TRANSPORT;
  strcpy(response, test_response);
  return DIPSTICK_OK;
}

static int expect(bool condition, const char *label)
{
  if (condition)
    return 0;
  fprintf(stderr, "SD file test failed: %s\n", label);
  return 1;
}

int main(void)
{
  int failures = 0;
  dipstick_service_init(fake_transport, NULL, 5000);

  dipstick_sd_list_t list;
  test_command = "dtapi sd list";
  test_response =
    "DTAPI/1 SDFILES\r\n"
    "F,ESP32.INI,128\r\n"
    "F,notes_1.txt,5\r\n"
    "END\r\n";
  int status = dipstick_service_sd_list(&list);
  failures += expect(status == DIPSTICK_OK && list.count == 2 &&
                     strcmp(list.files[0].name, "ESP32.INI") == 0 &&
                     list.files[0].size == 128 &&
                     strcmp(list.files[1].name, "notes_1.txt") == 0 &&
                     list.files[1].size == 5, "valid directory listing");

  dipstick_sd_info_t info;
  test_command = "dtapi sd info";
  test_response = "DTAPI/1 SDINFO\nP,1,FAT32\nEND\n";
  status = dipstick_service_sd_info(&info);
  failures += expect(status == DIPSTICK_OK && info.present &&
                     strcmp(info.filesystem, "FAT32") == 0,
                     "present card with filesystem");

  test_response = "DTAPI/1 SDINFO\r\nP,0,none\r\nEND\r\n";
  status = dipstick_service_sd_info(&info);
  failures += expect(status == DIPSTICK_OK && !info.present &&
                     strcmp(info.filesystem, "none") == 0,
                     "absent card response");

  test_response = "DTAPI/1 SDINFO\nP,0,FAT32\nEND\n";
  status = dipstick_service_sd_info(&info);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL,
                     "absent card cannot claim a filesystem");

  test_response = "DTAPI/1 SDINFO\nP,1,FAT32\nP,1,FAT16\nEND\n";
  status = dipstick_service_sd_info(&info);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL,
                     "duplicate card information record");

  test_command = "dtapi sd list";
  test_response =
    "DTAPI/1 SDFILES\nF,../private.ini,15\nEND\n";
  status = dipstick_service_sd_list(&list);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL && list.count == 0,
                     "unsafe filename in listing");

  uint8_t data[DIPSTICK_SD_FILE_MAX_BYTES];
  size_t length = 0;
  test_command = "dtapi sd read notes_1.txt";
  test_response =
    "DTAPI/1 SDFILE\r\n"
    "N,notes_1.txt\r\n"
    "S,5\r\n"
    "D,aGVs\r\n"
    "D,bG8=\r\n"
    "END\r\n";
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_OK && length == 5 &&
                     memcmp(data, "hello", 5) == 0,
                     "Base64 data split across records");

  test_response =
    "DTAPI/1 SDFILE\nN,notes_1.txt\nS,5\nD,aGVsbG8=\nEND\n";
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_OK && length == 5 &&
                     memcmp(data, "hello", 5) == 0,
                     "single Base64 record");

  test_response =
    "DTAPI/1 SDFILE\nN,notes_1.txt\nS,4\nD,aGVsbG8=\nEND\n";
  memset(data, 0xa5, sizeof(data));
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL && length == 0,
                     "declared size mismatch");
  failures += expect(data[0] == 0 && data[1] == 0 && data[2] == 0,
                     "partially decoded data cleared after protocol error");

  test_response =
    "DTAPI/1 SDFILE\nN,notes_1.txt\nS,0\nEND\n";
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_OK && length == 0,
                     "empty file response");

  test_response =
    "DTAPI/1 SDFILE\nN,notes_1.txt\nS,4097\nEND\n";
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_ERR_OVERFLOW && length == 0,
                     "oversized file rejected");

  test_response =
    "DTAPI/1 SDFILE\nN,notes_1.txt\nS,5\nD,aGVsbG8=\n";
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL,
                     "missing END terminator");

  test_response =
    "DTAPI/1 SDFILE\nN,notes_1.txt\nS,5\nD,aGVsbG8?\nEND\n";
  status = dipstick_service_sd_read("notes_1.txt", data, sizeof(data),
                                    &length);
  failures += expect(status == DIPSTICK_ERR_PROTOCOL,
                     "invalid Base64 character");

  test_command = "dtapi sd read ../secret";
  status = dipstick_service_sd_read("../secret", data, sizeof(data), &length);
  failures += expect(status == DIPSTICK_ERR_INVALID,
                     "path traversal blocked before transport");
  return failures == 0 ? 0 : 1;
}