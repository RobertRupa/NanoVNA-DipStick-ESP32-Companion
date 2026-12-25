#include "stm32_bootloader.h"

#include <string.h>

#include "esp_log.h"
#include "uart_bridge.h"

#define STM32_BOOTLOADER_ACK 0x79
#define STM32_FLASH_BASE 0x08000000U
#define STM32_FLASH_SIZE_REGISTER 0x1ffff7ccU
#define STM32_FLASH_PAGE_SIZE 2048U
#define STM32_FLASH_RESERVED_SIZE (8U * 1024U)
#define STM32_FLASH_PAGE_BATCH 32U
#define STM32_BOOTLOADER_TIMEOUT_MS 1500U
#define STM32_BOOTLOADER_ERASE_TIMEOUT_MS 10000U
#define STM32F303_DEVICE_ID 0x0422U

static const char *TAG = "stm32_bootloader";

static esp_err_t report_bootloader_error(const char *operation, esp_err_t err)
{
  if (err != ESP_OK)
    ESP_LOGE(TAG, "STM32 %s failed: %s", operation, esp_err_to_name(err));
  return err;
}

static esp_err_t receive_ack(uint32_t timeout_ms)
{
  uint8_t response;
  esp_err_t err = uart_bridge_raw_read(&response, sizeof(response), timeout_ms);
  if (err != ESP_OK)
    return err;
  return response == STM32_BOOTLOADER_ACK ? ESP_OK : ESP_FAIL;
}

static esp_err_t send_command(uint8_t command, uint32_t timeout_ms)
{
  const uint8_t request[] = {command, (uint8_t)~command};
  esp_err_t err = uart_bridge_raw_write(request, sizeof(request), timeout_ms);
  return err == ESP_OK ? receive_ack(timeout_ms) : err;
}

static esp_err_t synchronize_bootloader(void)
{
  const uint8_t sync = 0x7f;
  for (int attempt = 0; attempt < 3; attempt++) {
    esp_err_t err = uart_bridge_raw_write(&sync, sizeof(sync),
                                         STM32_BOOTLOADER_TIMEOUT_MS);
    if (err != ESP_OK)
      return err;
    err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
    if (err == ESP_OK)
      return ESP_OK;
    if (err != ESP_ERR_TIMEOUT && err != ESP_FAIL)
      return err;
  }
  return ESP_ERR_TIMEOUT;
}

static esp_err_t get_supported_commands(uint8_t commands[256], size_t *count)
{
  esp_err_t err = send_command(0x00, STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  uint8_t number;
  err = uart_bridge_raw_read(&number, sizeof(number),
                             STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;
  uint8_t response[256];
  size_t response_size = (size_t)number + 1;
  err = uart_bridge_raw_read(response, response_size,
                             STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;
  err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  *count = number;
  memcpy(commands, response + 1, *count);
  return ESP_OK;
}

static bool command_supported(const uint8_t *commands, size_t count,
                              uint8_t command)
{
  for (size_t i = 0; i < count; i++) {
    if (commands[i] == command)
      return true;
  }
  return false;
}

static esp_err_t get_device_id(uint16_t *device_id)
{
  esp_err_t err = send_command(0x02, STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;
  uint8_t number;
  err = uart_bridge_raw_read(&number, sizeof(number),
                             STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;
  if (number != 1)
    return ESP_FAIL;
  uint8_t id[2];
  err = uart_bridge_raw_read(id, sizeof(id), STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;
  err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
  if (err == ESP_OK)
    *device_id = (uint16_t)((uint16_t)id[0] << 8 | id[1]);
  return err;
}

static esp_err_t read_memory(uint32_t address, uint8_t *data, size_t length)
{
  if (length == 0 || length > 256)
    return ESP_ERR_INVALID_SIZE;
  esp_err_t err = send_command(0x11, STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  uint8_t address_frame[] = {
    (uint8_t)(address >> 24), (uint8_t)(address >> 16),
    (uint8_t)(address >> 8), (uint8_t)address, 0,
  };
  for (size_t i = 0; i < 4; i++)
    address_frame[4] ^= address_frame[i];
  err = uart_bridge_raw_write(address_frame, sizeof(address_frame),
                              STM32_BOOTLOADER_TIMEOUT_MS);
  if (err == ESP_OK)
    err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  uint8_t length_frame[] = {
    (uint8_t)(length - 1), (uint8_t)~(uint8_t)(length - 1),
  };
  err = uart_bridge_raw_write(length_frame, sizeof(length_frame),
                              STM32_BOOTLOADER_TIMEOUT_MS);
  if (err == ESP_OK)
    err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
  if (err == ESP_OK)
    err = uart_bridge_raw_read(data, length, STM32_BOOTLOADER_TIMEOUT_MS);
  return err;
}

static esp_err_t read_memory_range(uint32_t address, uint8_t *data,
                                   size_t length)
{
  while (length > 0) {
    size_t chunk = length > 256 ? 256 : length;
    esp_err_t err = read_memory(address, data, chunk);
    if (err != ESP_OK)
      return err;
    address += (uint32_t)chunk;
    data += chunk;
    length -= chunk;
  }
  return ESP_OK;
}

static esp_err_t erase_pages(uint16_t first_page, uint16_t page_count)
{
  if (page_count == 0 || page_count > STM32_FLASH_PAGE_BATCH)
    return ESP_ERR_INVALID_SIZE;
  esp_err_t err = send_command(0x44, STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  uint8_t frame[2 + STM32_FLASH_PAGE_BATCH * 2 + 1];
  uint16_t number = (uint16_t)(page_count - 1);
  frame[0] = (uint8_t)(number >> 8);
  frame[1] = (uint8_t)number;
  uint8_t checksum = frame[0] ^ frame[1];
  for (uint16_t i = 0; i < page_count; i++) {
    uint16_t page = (uint16_t)(first_page + i);
    size_t index = 2 + (size_t)i * 2;
    frame[index] = (uint8_t)(page >> 8);
    frame[index + 1] = (uint8_t)page;
    checksum ^= frame[index] ^ frame[index + 1];
  }
  size_t frame_size = 2 + (size_t)page_count * 2;
  frame[frame_size++] = checksum;
  err = uart_bridge_raw_write(frame, frame_size,
                              STM32_BOOTLOADER_ERASE_TIMEOUT_MS);
  if (err == ESP_OK)
    err = receive_ack(STM32_BOOTLOADER_ERASE_TIMEOUT_MS);
  return err;
}

static esp_err_t write_memory(uint32_t address, const uint8_t *data,
                              size_t length)
{
  if (length == 0 || length > 256 || (length & 1) != 0)
    return ESP_ERR_INVALID_SIZE;
  esp_err_t err = send_command(0x31, STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  uint8_t address_frame[] = {
    (uint8_t)(address >> 24), (uint8_t)(address >> 16),
    (uint8_t)(address >> 8), (uint8_t)address, 0,
  };
  for (size_t i = 0; i < 4; i++)
    address_frame[4] ^= address_frame[i];
  err = uart_bridge_raw_write(address_frame, sizeof(address_frame),
                              STM32_BOOTLOADER_TIMEOUT_MS);
  if (err == ESP_OK)
    err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
  if (err != ESP_OK)
    return err;

  uint8_t frame[1 + 256 + 1];
  frame[0] = (uint8_t)(length - 1);
  memcpy(frame + 1, data, length);
  uint8_t checksum = frame[0];
  for (size_t i = 0; i < length; i++)
    checksum ^= data[i];
  frame[length + 1] = checksum;
  err = uart_bridge_raw_write(frame, length + 2,
                              STM32_BOOTLOADER_TIMEOUT_MS);
  if (err == ESP_OK)
    err = receive_ack(STM32_BOOTLOADER_TIMEOUT_MS);
  return err;
}

static esp_err_t write_memory_range(uint32_t address, const uint8_t *data,
                                    size_t length)
{
  if ((length & 1U) != 0)
    return ESP_ERR_INVALID_SIZE;
  while (length > 0) {
    size_t chunk = length > 256 ? 256 : length;
    esp_err_t err = write_memory(address, data, chunk);
    if (err != ESP_OK)
      return err;
    address += (uint32_t)chunk;
    data += chunk;
    length -= chunk;
  }
  return ESP_OK;
}

static uint32_t read_le32(const uint8_t *bytes)
{
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static bool valid_vectors(const uint8_t *image, uint32_t ram_size,
                          const stm32_image_segment_t *segments,
                          size_t segment_count)
{
  uint32_t stack_pointer = read_le32(image);
  uint32_t reset_vector = read_le32(image + 4);
  uint32_t reset_address = reset_vector & ~1U;
  if (stack_pointer < 0x20000000U ||
      stack_pointer > 0x20000000U + ram_size ||
      (stack_pointer & 3U) != 0 || (reset_vector & 1U) == 0 ||
      reset_address < STM32_FLASH_BASE + 8)
    return false;

  for (size_t i = 0; i < segment_count; i++) {
    uint64_t end = (uint64_t)segments[i].address + segments[i].size;
    if (reset_address >= segments[i].address && reset_address < end)
      return true;
  }
  return false;
}

esp_err_t stm32_bootloader_program(const stm32_image_segment_t *segments,
                                   size_t segment_count,
                                   stm32_image_read_fn read_image,
                                   void *context, bool *erase_started)
{
  if (segments == NULL || segment_count == 0 ||
      segment_count > STM32_BOOTLOADER_MAX_SEGMENTS || read_image == NULL ||
      erase_started == NULL)
    return ESP_ERR_INVALID_SIZE;
  *erase_started = false;

  size_t image_size = 0;
  uint64_t previous_end = STM32_FLASH_BASE;
  for (size_t i = 0; i < segment_count; i++) {
    uint64_t end = (uint64_t)segments[i].address + segments[i].size;
    if (segments[i].size == 0 || segments[i].address < STM32_FLASH_BASE ||
        end > UINT32_MAX || end <= segments[i].address ||
        segments[i].address < previous_end ||
        segments[i].size > STM32_BOOTLOADER_MAX_IMAGE_SIZE - image_size) {
      ESP_LOGE(TAG,
               "Invalid STM32 image segment %u: address=0x%08x size=%u previous_end=0x%08x",
               (unsigned)i, (unsigned)segments[i].address,
               (unsigned)segments[i].size, (unsigned)previous_end);
      return ESP_ERR_INVALID_SIZE;
    }
    if (i == 0 && (segments[i].address != STM32_FLASH_BASE ||
                   segments[i].size < 8)) {
      ESP_LOGE(TAG,
               "STM32 application segment must start at 0x%08x and include reset vectors",
               (unsigned)STM32_FLASH_BASE);
      return ESP_ERR_INVALID_SIZE;
    }
    image_size += segments[i].size;
    previous_end = end;
  }

  uint8_t commands[256];
  size_t command_count = 0;
  uint16_t device_id = 0;
  uint8_t flash_size_bytes[2];
  uint8_t image_block[256];
  uint8_t page_buffer[STM32_FLASH_PAGE_SIZE];
  uint8_t verify_page[STM32_FLASH_PAGE_SIZE];
  size_t first_block_size = segments[0].size < sizeof(image_block)
                              ? segments[0].size : sizeof(image_block);
  esp_err_t err = read_image(context, image_block, first_block_size);
  if (err != ESP_OK)
    return report_bootloader_error("initial image data read", err);

  err = synchronize_bootloader();
  if (err != ESP_OK)
    return report_bootloader_error("ROM bootloader synchronization", err);
  err = get_supported_commands(commands, &command_count);
  if (err != ESP_OK)
    return report_bootloader_error("GET command list", err);
  err = get_device_id(&device_id);
  if (err != ESP_OK)
    return report_bootloader_error("GET device ID", err);
  if (device_id != STM32F303_DEVICE_ID ||
      !command_supported(commands, command_count, 0x11) ||
      !command_supported(commands, command_count, 0x31) ||
      !command_supported(commands, command_count, 0x44))
    return ESP_ERR_NOT_SUPPORTED;

  err = read_memory(STM32_FLASH_SIZE_REGISTER, flash_size_bytes,
                    sizeof(flash_size_bytes));
  if (err != ESP_OK)
    return report_bootloader_error("flash-size read", err);
  uint16_t reported_flash_size_kb = (uint16_t)(flash_size_bytes[0] |
                                               (uint16_t)flash_size_bytes[1] << 8);
  ESP_LOGI(TAG, "STM32 ROM reports %u KiB flash",
           (unsigned)reported_flash_size_kb);
  if (reported_flash_size_kb != 128 && reported_flash_size_kb != 256)
    return ESP_ERR_NOT_SUPPORTED;
  uint16_t flash_size_kb = reported_flash_size_kb;
#if CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB != 0
  if (CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB != 128 &&
      CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB != 256)
    return ESP_ERR_INVALID_ARG;
  flash_size_kb = CONFIG_DIPSTICK_STM32_FLASH_SIZE_KB;
  if (flash_size_kb != reported_flash_size_kb) {
    ESP_LOGW(TAG,
             "STM32 ROM reports %u KiB; configured flash size override is %u KiB",
             (unsigned)reported_flash_size_kb, (unsigned)flash_size_kb);
  }
#endif
  uint32_t flash_size = (uint32_t)flash_size_kb * 1024U;
  uint32_t application_end = STM32_FLASH_BASE + flash_size -
                             STM32_FLASH_RESERVED_SIZE;
  for (size_t i = 0; i < segment_count; i++) {
    uint64_t segment_end = (uint64_t)segments[i].address + segments[i].size;
    if (segment_end > application_end) {
      ESP_LOGE(TAG,
               "STM32 image segment %u [0x%08x, 0x%08x) exceeds application limit 0x%08x (%u KiB flash, final 8 KiB reserved)",
               (unsigned)i, (unsigned)segments[i].address,
               (unsigned)segment_end, (unsigned)application_end,
               (unsigned)flash_size_kb);
      return ESP_ERR_INVALID_SIZE;
    }
  }
  uint32_t ram_size = reported_flash_size_kb == 128
                        ? 32U * 1024U : 40U * 1024U;
  if (!valid_vectors(image_block, ram_size, segments, segment_count)) {
    ESP_LOGE(TAG,
             "STM32 application vectors invalid: stack=0x%08x reset=0x%08x",
             (unsigned)read_le32(image_block),
             (unsigned)read_le32(image_block + 4));
    return ESP_ERR_INVALID_SIZE;
  }

  bool page_used[STM32_BOOTLOADER_MAX_IMAGE_SIZE /
                 STM32_FLASH_PAGE_SIZE] = {false};
  for (size_t i = 0; i < segment_count; i++) {
    uint32_t first_page = (segments[i].address - STM32_FLASH_BASE) /
                          STM32_FLASH_PAGE_SIZE;
    uint32_t last_page = (uint32_t)(((uint64_t)segments[i].address +
                                     segments[i].size - 1 - STM32_FLASH_BASE) /
                                    STM32_FLASH_PAGE_SIZE);
    if (last_page >= sizeof(page_used) / sizeof(page_used[0])) {
      ESP_LOGE(TAG,
               "STM32 image segment %u ends beyond supported flash page range (last page %u)",
               (unsigned)i, (unsigned)last_page);
      return ESP_ERR_INVALID_SIZE;
    }
    for (uint32_t page = first_page; page <= last_page; page++)
      page_used[page] = true;
  }

  for (uint32_t page = 0;
       page < sizeof(page_used) / sizeof(page_used[0]); page++) {
    if (!page_used[page])
      continue;
    uint32_t page_address = STM32_FLASH_BASE +
                            page * STM32_FLASH_PAGE_SIZE;
    uint32_t page_end = page_address + STM32_FLASH_PAGE_SIZE;
    size_t covered_size = 0;
    for (size_t i = 0; i < segment_count; i++) {
      uint32_t segment_start = segments[i].address;
      uint32_t segment_end = (uint32_t)(segments[i].address +
                                        segments[i].size);
      uint32_t overlap_start = segment_start > page_address
                                 ? segment_start : page_address;
      uint32_t overlap_end = segment_end < page_end ? segment_end : page_end;
      if (overlap_start < overlap_end)
        covered_size += overlap_end - overlap_start;
    }
    if (covered_size < STM32_FLASH_PAGE_SIZE) {
      err = read_memory_range(page_address, page_buffer,
                              sizeof(page_buffer));
      if (err != ESP_OK)
        return report_bootloader_error("flash preservation read", err);
    }
  }

  ESP_LOGI(TAG, "Programming STM32F303 device 0x%04x, %u KiB flash, %u bytes in %u segments",
           device_id, (unsigned)flash_size_kb, (unsigned)image_size,
           (unsigned)segment_count);
  for (uint32_t page = 0;
       page < sizeof(page_used) / sizeof(page_used[0]); page++) {
    if (!page_used[page])
      continue;

    uint32_t page_address = STM32_FLASH_BASE +
                            page * STM32_FLASH_PAGE_SIZE;
    uint32_t page_end = page_address + STM32_FLASH_PAGE_SIZE;
    size_t covered_size = 0;
    for (size_t i = 0; i < segment_count; i++) {
      uint32_t segment_start = segments[i].address;
      uint32_t segment_end = (uint32_t)(segments[i].address +
                                        segments[i].size);
      uint32_t overlap_start = segment_start > page_address
                                 ? segment_start : page_address;
      uint32_t overlap_end = segment_end < page_end ? segment_end : page_end;
      if (overlap_start < overlap_end)
        covered_size += overlap_end - overlap_start;
    }
    if (covered_size < STM32_FLASH_PAGE_SIZE) {
      err = read_memory_range(page_address, page_buffer,
                              sizeof(page_buffer));
      if (err != ESP_OK)
        return report_bootloader_error("flash preservation read", err);
    } else {
      memset(page_buffer, 0xff, sizeof(page_buffer));
    }

    for (size_t i = 0; i < segment_count; i++) {
      uint32_t segment_start = segments[i].address;
      uint32_t segment_end = (uint32_t)(segments[i].address +
                                        segments[i].size);
      uint32_t overlap_start = segment_start > page_address
                                 ? segment_start : page_address;
      uint32_t overlap_end = segment_end < page_end ? segment_end : page_end;
      if (overlap_start >= overlap_end)
        continue;

      size_t segment_offset = overlap_start - segment_start;
      size_t write_length = overlap_end - overlap_start;
      uint8_t *destination = page_buffer + (overlap_start - page_address);
      size_t cached = 0;
      if (i == 0 && segment_offset < first_block_size) {
        cached = first_block_size - segment_offset;
        if (cached > write_length)
          cached = write_length;
        memcpy(destination, image_block + segment_offset, cached);
      }
      if (cached < write_length) {
        err = read_image(context, destination + cached,
                         write_length - cached);
        if (err != ESP_OK)
          return report_bootloader_error("image segment data read", err);
      }
    }

    *erase_started = true;
    err = erase_pages((uint16_t)page, 1);
    if (err != ESP_OK)
      return report_bootloader_error("page erase", err);
    err = write_memory_range(page_address, page_buffer, sizeof(page_buffer));
    if (err != ESP_OK)
      return report_bootloader_error("page write", err);
    err = read_memory_range(page_address, verify_page, sizeof(verify_page));
    if (err != ESP_OK)
      return report_bootloader_error("page verification read", err);
    if (memcmp(page_buffer, verify_page, sizeof(page_buffer)) != 0) {
      ESP_LOGE(TAG, "STM32 page verification mismatch at 0x%08x",
               (unsigned)page_address);
      return ESP_FAIL;
    }
  }

  ESP_LOGI(TAG, "STM32 firmware segments programmed and verified");
  return ESP_OK;
}