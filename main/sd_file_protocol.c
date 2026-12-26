#include "sd_file_protocol.h"

#include <string.h>

#define SD_FILE_FRAME_HEADER_SIZE 9U
#define SD_FILE_FRAME_CRC_SIZE 2U
#define SD_FILE_FRAME_DECODED_MAX \
  (SD_FILE_FRAME_HEADER_SIZE + SD_FILE_PROTOCOL_MAX_PAYLOAD + \
   SD_FILE_FRAME_CRC_SIZE)

uint16_t sd_file_protocol_crc16(const uint8_t *data, size_t length)
{
  uint16_t crc = 0xffffU;
  for (size_t i = 0; i < length; i++) {
    crc ^= (uint16_t)data[i] << 8;
    for (unsigned bit = 0; bit < 8; bit++)
      crc = (crc & 0x8000U) != 0 ? (uint16_t)((crc << 1) ^ 0x1021U) :
                                   (uint16_t)(crc << 1);
  }
  return crc;
}

static bool cobs_encode(const uint8_t *input, size_t input_length,
                        uint8_t *output, size_t capacity,
                        size_t *output_length)
{
  if (capacity == 0)
    return false;
  size_t code_index = 0;
  size_t write_index = 1;
  uint8_t code = 1;
  for (size_t read_index = 0; read_index < input_length; read_index++) {
    if (input[read_index] == 0) {
      if (code_index >= capacity || write_index > capacity)
        return false;
      output[code_index] = code;
      code_index = write_index++;
      code = 1;
    } else {
      if (write_index >= capacity)
        return false;
      output[write_index++] = input[read_index];
      code++;
      if (code == 0xffU) {
        output[code_index] = code;
        code_index = write_index++;
        if (code_index >= capacity)
          return false;
        code = 1;
      }
    }
  }
  if (code_index >= capacity || write_index > capacity)
    return false;
  output[code_index] = code;
  *output_length = write_index;
  return true;
}

static bool cobs_decode(const uint8_t *input, size_t input_length,
                        uint8_t *output, size_t capacity,
                        size_t *output_length)
{
  size_t read_index = 0;
  size_t write_index = 0;
  while (read_index < input_length) {
    uint8_t code = input[read_index++];
    if (code == 0 || (size_t)(code - 1U) > input_length - read_index ||
        (size_t)(code - 1U) > capacity - write_index)
      return false;
    for (uint8_t i = 1; i < code; i++)
      output[write_index++] = input[read_index++];
    if (code != 0xffU && read_index < input_length) {
      if (write_index >= capacity)
        return false;
      output[write_index++] = 0;
    }
  }
  *output_length = write_index;
  return true;
}

bool sd_file_protocol_encode(const sd_file_frame_t *frame, uint8_t *wire,
                             size_t capacity, size_t *wire_length)
{
  if (frame == NULL || wire == NULL || wire_length == NULL || capacity < 2U ||
      frame->payload_length > SD_FILE_PROTOCOL_MAX_PAYLOAD)
    return false;

  uint8_t decoded[SD_FILE_FRAME_DECODED_MAX];
  size_t content_length = SD_FILE_FRAME_HEADER_SIZE + frame->payload_length;
  decoded[0] = frame->operation;
  decoded[1] = (uint8_t)frame->sequence;
  decoded[2] = (uint8_t)(frame->sequence >> 8);
  decoded[3] = (uint8_t)frame->offset;
  decoded[4] = (uint8_t)(frame->offset >> 8);
  decoded[5] = (uint8_t)(frame->offset >> 16);
  decoded[6] = (uint8_t)(frame->offset >> 24);
  decoded[7] = (uint8_t)frame->payload_length;
  decoded[8] = (uint8_t)(frame->payload_length >> 8);
  memcpy(decoded + SD_FILE_FRAME_HEADER_SIZE, frame->payload,
         frame->payload_length);
  uint16_t crc = sd_file_protocol_crc16(decoded, content_length);
  decoded[content_length] = (uint8_t)crc;
  decoded[content_length + 1U] = (uint8_t)(crc >> 8);

  size_t encoded_length;
  if (!cobs_encode(decoded, content_length + SD_FILE_FRAME_CRC_SIZE,
                   wire, capacity - 1U, &encoded_length) ||
      encoded_length + 1U > capacity)
    return false;
  wire[encoded_length] = 0;
  *wire_length = encoded_length + 1U;
  return true;
}

bool sd_file_protocol_decode(const uint8_t *wire, size_t wire_length,
                             sd_file_frame_t *frame)
{
  if (wire == NULL || frame == NULL || wire_length < 2U ||
      wire_length > SD_FILE_PROTOCOL_MAX_WIRE || wire[wire_length - 1U] != 0)
    return false;

  uint8_t decoded[SD_FILE_FRAME_DECODED_MAX];
  size_t decoded_length;
  if (!cobs_decode(wire, wire_length - 1U, decoded, sizeof(decoded),
                   &decoded_length) ||
      decoded_length < SD_FILE_FRAME_HEADER_SIZE + SD_FILE_FRAME_CRC_SIZE)
    return false;

  uint16_t payload_length = (uint16_t)decoded[7] |
                            ((uint16_t)decoded[8] << 8);
  size_t content_length = SD_FILE_FRAME_HEADER_SIZE + payload_length;
  if (payload_length > SD_FILE_PROTOCOL_MAX_PAYLOAD ||
      decoded_length != content_length + SD_FILE_FRAME_CRC_SIZE)
    return false;
  uint16_t expected_crc = (uint16_t)decoded[content_length] |
                          ((uint16_t)decoded[content_length + 1U] << 8);
  if (sd_file_protocol_crc16(decoded, content_length) != expected_crc)
    return false;

  frame->operation = decoded[0];
  frame->sequence = (uint16_t)decoded[1] | ((uint16_t)decoded[2] << 8);
  frame->offset = (uint32_t)decoded[3] | ((uint32_t)decoded[4] << 8) |
                  ((uint32_t)decoded[5] << 16) |
                  ((uint32_t)decoded[6] << 24);
  frame->payload_length = payload_length;
  memcpy(frame->payload, decoded + SD_FILE_FRAME_HEADER_SIZE, payload_length);
  return true;
}

static bool reserved_root_name(const char *name, size_t length)
{
  if (length != 12U)
    return false;
  static const char prefix[] = "DTAP";
  for (size_t i = 0; i < sizeof(prefix) - 1U; i++)
    if ((name[i] >= 'a' && name[i] <= 'z' ? name[i] - 'a' + 'A' : name[i]) !=
        prefix[i])
      return false;
  for (size_t i = 4; i < 8; i++)
    if (!((name[i] >= '0' && name[i] <= '9') ||
          (name[i] >= 'a' && name[i] <= 'f') ||
          (name[i] >= 'A' && name[i] <= 'F')))
      return false;
  if (name[8] != '.')
    return false;
  static const char suffixes[][4] = {"TMP", "BAK"};
  for (size_t suffix = 0; suffix < sizeof(suffixes) / sizeof(suffixes[0]);
       suffix++) {
    bool matches = true;
    for (size_t i = 0; i < 3U; i++) {
      char ch = name[9U + i];
      if (ch >= 'a' && ch <= 'z')
        ch = (char)(ch - 'a' + 'A');
      if (ch != suffixes[suffix][i])
        matches = false;
    }
    if (matches)
      return true;
  }
  return false;
}

bool sd_file_protocol_component_valid(const char *name, size_t length)
{
  if (name == NULL || length == 0 || length > SD_FILE_PROTOCOL_MAX_PATH ||
      (length == 1U && name[0] == '.') ||
      (length == 2U && name[0] == '.' && name[1] == '.'))
    return false;
  for (size_t i = 0; i < length; i++) {
    unsigned char ch = (unsigned char)name[i];
    if (ch < 0x20U || ch == 0x7fU || ch == '/' || ch == '\\' || ch == ':')
      return false;
  }
  for (size_t i = 0; i < length;) {
    uint8_t first = (uint8_t)name[i++];
    if (first < 0x80U)
      continue;
    uint32_t codepoint;
    size_t continuation_count;
    if (first >= 0xc2U && first <= 0xdfU) {
      codepoint = first & 0x1fU;
      continuation_count = 1U;
    } else if (first >= 0xe0U && first <= 0xefU) {
      codepoint = first & 0x0fU;
      continuation_count = 2U;
    } else if (first >= 0xf0U && first <= 0xf4U) {
      codepoint = first & 0x07U;
      continuation_count = 3U;
    } else {
      return false;
    }
    if (continuation_count > length - i)
      return false;
    for (size_t continuation = 0; continuation < continuation_count;
         continuation++) {
      uint8_t next = (uint8_t)name[i++];
      if ((next & 0xc0U) != 0x80U)
        return false;
      codepoint = (codepoint << 6) | (next & 0x3fU);
    }
    if ((continuation_count == 1U && codepoint < 0x80U) ||
        (continuation_count == 2U && codepoint < 0x800U) ||
        (continuation_count == 3U && codepoint < 0x10000U) ||
        (codepoint >= 0xd800U && codepoint <= 0xdfffU) ||
        codepoint > 0x10ffffU)
      return false;
  }
  return true;
}

bool sd_file_protocol_path_valid(const char *path, size_t length,
                                 bool allow_root)
{
  if (path == NULL || length > SD_FILE_PROTOCOL_MAX_PATH ||
      (length == 0 && !allow_root))
    return false;
  if (length == 0)
    return true;

  size_t component_start = 0;
  for (size_t i = 0; i <= length; i++) {
    if (i < length && path[i] != '/')
      continue;
    size_t component_length = i - component_start;
    if (!sd_file_protocol_component_valid(path + component_start,
                                          component_length))
      return false;
    if (component_start == 0 &&
        reserved_root_name(path, component_length))
      return false;
    component_start = i + 1U;
  }
  return true;
}