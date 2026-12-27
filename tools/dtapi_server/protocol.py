"""COBS and CRC framing used by the DTAPI/1 SD file protocol."""

from dataclasses import dataclass
import struct


MAX_PAYLOAD = 128
MAX_PATH = 126
MAX_WIRE = 141
HEADER = struct.Struct("<BHIH")
CRC_SIZE = 2

OP_LIST = 0x01
OP_STAT = 0x02
OP_GET = 0x03
OP_PUT_BEGIN = 0x04
OP_PUT_DATA = 0x05
OP_PUT_END = 0x06
OP_ABORT = 0x07
OP_DELETE = 0x08
OP_MKDIR = 0x09
OP_ACK = 0x80
OP_NAK = 0x81
OP_DATA = 0x82

NAK_INVALID = 1
NAK_BAD_FRAME = 2
NAK_INVALID_SIZE = 3
NAK_NOT_FOUND = 5
NAK_EXISTS = 6
NAK_STATE = 9
NAK_TOO_LARGE = 11
NAK_IS_DIRECTORY = 12


@dataclass(frozen=True)
class Frame:
    operation: int
    sequence: int = 0
    offset: int = 0
    payload: bytes = b""

    def __post_init__(self):
        if not 0 <= self.operation <= 0xFF:
            raise ValueError("operation must fit in one byte")
        if not 0 <= self.sequence <= 0xFFFF:
            raise ValueError("sequence must fit in two bytes")
        if not 0 <= self.offset <= 0xFFFFFFFF:
            raise ValueError("offset must fit in four bytes")
        if len(self.payload) > MAX_PAYLOAD:
            raise ValueError("frame payload exceeds 128 bytes")


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def cobs_encode(data: bytes) -> bytes:
    output = bytearray([0])
    code_index = 0
    code = 1
    for byte in data:
        if byte == 0:
            output[code_index] = code
            code_index = len(output)
            output.append(0)
            code = 1
        else:
            output.append(byte)
            code += 1
            if code == 0xFF:
                output[code_index] = code
                code_index = len(output)
                output.append(0)
                code = 1
    output[code_index] = code
    return bytes(output)


def cobs_decode(data: bytes) -> bytes:
    if not data:
        raise ValueError("empty COBS frame")
    output = bytearray()
    index = 0
    while index < len(data):
        code = data[index]
        index += 1
        if code == 0 or index + code - 1 > len(data):
            raise ValueError("invalid COBS frame")
        output.extend(data[index:index + code - 1])
        index += code - 1
        if code != 0xFF and index < len(data):
            output.append(0)
    return bytes(output)


def encode_frame(frame: Frame) -> bytes:
    header = HEADER.pack(
        frame.operation, frame.sequence, frame.offset, len(frame.payload)
    )
    body = header + frame.payload
    content = body + struct.pack("<H", crc16(body))
    wire = cobs_encode(content) + b"\x00"
    if len(wire) > MAX_WIRE:
        raise ValueError("encoded frame exceeds DTAPI wire limit")
    return wire


def decode_frame(wire: bytes) -> Frame:
    if len(wire) < 2 or len(wire) > MAX_WIRE or wire[-1] != 0:
        raise ValueError("invalid DTAPI wire frame")
    decoded = cobs_decode(wire[:-1])
    if len(decoded) < HEADER.size + CRC_SIZE:
        raise ValueError("DTAPI frame is too short")
    operation, sequence, offset, payload_length = HEADER.unpack_from(decoded)
    if payload_length > MAX_PAYLOAD or len(decoded) != HEADER.size + payload_length + CRC_SIZE:
        raise ValueError("invalid DTAPI payload length")
    expected_crc = struct.unpack_from("<H", decoded, len(decoded) - CRC_SIZE)[0]
    if crc16(decoded[:-CRC_SIZE]) != expected_crc:
        raise ValueError("DTAPI CRC mismatch")
    return Frame(operation, sequence, offset, decoded[HEADER.size:-CRC_SIZE])


def validate_path(path: str, allow_root: bool = False) -> str:
    if not isinstance(path, str):
        raise ValueError("path must be text")
    try:
        encoded = path.encode("utf-8")
    except UnicodeEncodeError as error:
        raise ValueError("path is not valid UTF-8") from error
    if len(encoded) > MAX_PATH:
        raise ValueError("path exceeds the 126-byte DTAPI limit")
    if not path:
        if allow_root:
            return path
        raise ValueError("file path is required")

    components = path.split("/")
    if any(not component or component in (".", "..") for component in components):
        raise ValueError("path contains an invalid component")
    for component in components:
        component_bytes = component.encode("utf-8")
        if any(byte < 0x20 or byte in (0x7F, ord("\\"), ord(":"))
               for byte in component_bytes):
            raise ValueError("path contains a forbidden character")
    if len(components[0].encode("utf-8")) == 12:
        root_name = components[0]
        if (root_name[:4].upper() == "DTAP"
                and all(char in "0123456789abcdefABCDEF" for char in root_name[4:8])
                and root_name[8] == "."
                and root_name[9:].upper() in ("TMP", "BAK")):
            raise ValueError("path names a reserved DTAPI transaction file")
    return path