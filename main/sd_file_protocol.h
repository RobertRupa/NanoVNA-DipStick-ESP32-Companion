#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SD_FILE_PROTOCOL_MAX_PAYLOAD 128U
#define SD_FILE_PROTOCOL_MAX_PATH 126U
#define SD_FILE_PROTOCOL_MAX_WIRE 141U

typedef enum {
  SD_FILE_OP_LIST = 0x01,
  SD_FILE_OP_STAT = 0x02,
  SD_FILE_OP_GET = 0x03,
  SD_FILE_OP_PUT_BEGIN = 0x04,
  SD_FILE_OP_PUT_DATA = 0x05,
  SD_FILE_OP_PUT_END = 0x06,
  SD_FILE_OP_ABORT = 0x07,
  SD_FILE_OP_DELETE = 0x08,
  SD_FILE_OP_MKDIR = 0x09,
  SD_FILE_OP_ACK = 0x80,
  SD_FILE_OP_NAK = 0x81,
  SD_FILE_OP_DATA = 0x82,
} sd_file_operation_t;

typedef struct {
  uint8_t operation;
  uint16_t sequence;
  uint32_t offset;
  uint16_t payload_length;
  uint8_t payload[SD_FILE_PROTOCOL_MAX_PAYLOAD];
} sd_file_frame_t;

uint16_t sd_file_protocol_crc16(const uint8_t *data, size_t length);
bool sd_file_protocol_encode(const sd_file_frame_t *frame, uint8_t *wire,
                             size_t capacity, size_t *wire_length);
bool sd_file_protocol_decode(const uint8_t *wire, size_t wire_length,
                             sd_file_frame_t *frame);
bool sd_file_protocol_component_valid(const char *name, size_t length);
bool sd_file_protocol_path_valid(const char *path, size_t length,
                                 bool allow_root);