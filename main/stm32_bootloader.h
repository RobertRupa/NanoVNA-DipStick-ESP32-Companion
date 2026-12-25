#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define STM32_BOOTLOADER_MAX_IMAGE_SIZE ((256U * 1024U) - (8U * 1024U))
#define STM32_BOOTLOADER_MAX_SEGMENTS 4U

typedef struct {
  uint32_t address;
  size_t size;
} stm32_image_segment_t;

typedef esp_err_t (*stm32_image_read_fn)(void *context, uint8_t *buffer,
                                         size_t length);

esp_err_t stm32_bootloader_program(const stm32_image_segment_t *segments,
                                   size_t segment_count,
                                   stm32_image_read_fn read_image,
                                   void *context, bool *erase_started);