#include "../main/sd_file_protocol.h"

#include <stdio.h>
#include <string.h>

static bool expect(bool condition, const char *message)
{
  if (condition)
    return true;
  fprintf(stderr, "%s\n", message);
  return false;
}

int main(void)
{
  bool passed = expect(sd_file_protocol_crc16(
                          (const uint8_t *)"123456789", 9U) == 0x29b1U,
                      "CRC-16/CCITT-FALSE vector did not match") &&
                expect(SD_FILE_OP_DELETE == 0x08U,
                       "DELETE operation value changed") &&
                expect(SD_FILE_OP_MKDIR == 0x09U,
                       "MKDIR operation value changed") &&
                expect(sd_file_protocol_path_valid("", 0U, true),
                       "root directory should be a valid LIST path") &&
                expect(!sd_file_protocol_path_valid("", 0U, false),
                       "empty file path should be rejected") &&
                expect(sd_file_protocol_path_valid("assets/font.bin", 15U,
                                                   false),
                       "valid nested file path was rejected") &&
                expect(sd_file_protocol_path_valid("directory/very-long-filename.bin", 32U,
                                                   false),
                       "long path component supported by DTAPI was rejected") &&
                expect(sd_file_protocol_path_valid("nested/DTAP1A2B.TMP", 19U,
                                                   false),
                       "reserved root staging name should remain valid in a subdirectory") &&
                expect(sd_file_protocol_component_valid("my long file name.bin", 21U),
                       "spaces and long file-name components should be supported") &&
                expect(!sd_file_protocol_path_valid("../secret", 9U, false),
                       "parent traversal path was accepted") &&
                expect(!sd_file_protocol_path_valid("a//b", 4U, false),
                       "empty path component was accepted") &&
                expect(!sd_file_protocol_path_valid("DTAP1A2B.TMP", 12U,
                                                   false),
                       "reserved staging file name was accepted");

  sd_file_frame_t request = {
    .operation = SD_FILE_OP_PUT_DATA,
    .sequence = 0x1234U,
    .offset = 0x78563412U,
    .payload_length = 5U,
    .payload = {0x00, 0x01, 0x00, 0xfe, 0xff},
  };
  uint8_t wire[SD_FILE_PROTOCOL_MAX_WIRE];
  size_t wire_length = 0;
  sd_file_frame_t decoded;
  passed &= expect(sd_file_protocol_encode(&request, wire, sizeof(wire),
                                           &wire_length),
                   "valid file-transfer frame could not be encoded");
  passed &= expect(wire_length > 1U && wire[wire_length - 1U] == 0,
                   "encoded frame did not end with a zero delimiter");
  passed &= expect(sd_file_protocol_decode(wire, wire_length, &decoded),
                   "encoded frame could not be decoded");
  passed &= expect(decoded.operation == request.operation &&
                   decoded.sequence == request.sequence &&
                   decoded.offset == request.offset &&
                   decoded.payload_length == request.payload_length &&
                   memcmp(decoded.payload, request.payload,
                          request.payload_length) == 0,
                   "frame round trip changed fields or binary payload");

  wire[wire_length - 2U] ^= 0x01U;
  passed &= expect(!sd_file_protocol_decode(wire, wire_length, &decoded),
                   "corrupt frame CRC was accepted");
  passed &= expect(!sd_file_protocol_decode(wire, wire_length - 1U, &decoded),
                   "frame without delimiter was accepted");
  for (size_t length = 0; length <= SD_FILE_PROTOCOL_MAX_PAYLOAD; length++) {
    request.payload_length = (uint16_t)length;
    for (size_t i = 0; i < length; i++)
      request.payload[i] = i % 7U == 0 ? 0 : (uint8_t)(i * 37U + length);
    bool encoded = sd_file_protocol_encode(&request, wire, sizeof(wire),
                                           &wire_length);
    passed &= expect(encoded, "valid payload length could not be encoded");
    bool decoded_ok = encoded &&
                      sd_file_protocol_decode(wire, wire_length, &decoded);
    passed &= expect(decoded_ok, "valid payload length could not be decoded");
    passed &= expect(decoded_ok && decoded.payload_length == length &&
                     memcmp(decoded.payload, request.payload, length) == 0,
                     "payload sweep changed length or binary bytes");
  }
  request.payload_length = SD_FILE_PROTOCOL_MAX_PAYLOAD + 1U;
  passed &= expect(!sd_file_protocol_encode(&request, wire, sizeof(wire),
                                            &wire_length),
                   "oversized frame payload was accepted");
  static const uint8_t delete_path[] = "assets/old.bin";
  request.operation = SD_FILE_OP_DELETE;
  request.sequence = 1U;
  request.offset = 0U;
  request.payload_length = sizeof(delete_path) - 1U;
  memcpy(request.payload, delete_path, sizeof(delete_path) - 1U);
  bool delete_encoded = sd_file_protocol_encode(&request, wire, sizeof(wire),
                                                &wire_length);
  passed &= expect(delete_encoded &&
                   sd_file_protocol_decode(wire, wire_length, &decoded) &&
                   decoded.operation == SD_FILE_OP_DELETE &&
                   decoded.sequence == request.sequence &&
                   decoded.payload_length == request.payload_length &&
                   memcmp(decoded.payload, delete_path,
                          sizeof(delete_path) - 1U) == 0,
                   "DELETE request did not survive frame encoding");
  static const uint8_t directory_path[] = "assets/fonts";
  request.operation = SD_FILE_OP_MKDIR;
  request.sequence = 1U;
  request.offset = 0U;
  request.payload_length = sizeof(directory_path) - 1U;
  memcpy(request.payload, directory_path, sizeof(directory_path) - 1U);
  bool mkdir_encoded = sd_file_protocol_encode(&request, wire, sizeof(wire),
                                               &wire_length);
  passed &= expect(mkdir_encoded &&
                   sd_file_protocol_decode(wire, wire_length, &decoded) &&
                   decoded.operation == SD_FILE_OP_MKDIR &&
                   decoded.sequence == request.sequence &&
                   decoded.payload_length == request.payload_length &&
                   memcmp(decoded.payload, directory_path,
                          sizeof(directory_path) - 1U) == 0,
                   "MKDIR request did not survive frame encoding");
  return passed ? 0 : 1;
}