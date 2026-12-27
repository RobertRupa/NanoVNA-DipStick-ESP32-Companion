"""Serial session loop for the local DTAPI/1 SD file peer."""

import argparse
import logging
from pathlib import Path
import struct
import sys
from typing import BinaryIO

from .protocol import (
    MAX_PAYLOAD,
    MAX_WIRE,
    NAK_BAD_FRAME,
    NAK_EXISTS,
    NAK_INVALID,
    NAK_INVALID_SIZE,
    NAK_IS_DIRECTORY,
    NAK_NOT_FOUND,
    NAK_STATE,
    NAK_TOO_LARGE,
    OP_ABORT,
    OP_ACK,
    OP_DATA,
    OP_DELETE,
    OP_GET,
    OP_LIST,
    OP_MKDIR,
    OP_NAK,
    OP_PUT_BEGIN,
    OP_PUT_DATA,
    OP_PUT_END,
    OP_STAT,
    Frame,
    decode_frame,
    encode_frame,
)
from .store import MAX_FILE_SIZE, FileStore, PathViolationError, UploadTransaction


LOG = logging.getLogger("dtapi_server")
LIST_PAGE_SIZE = 100
HANDSHAKE = b"dtapi file\r"


def _read_frame(serial_port: BinaryIO) -> Frame | None:
    wire = bytearray()
    while True:
        byte = serial_port.read(1)
        if not byte:
            return None
        wire.extend(byte)
        if len(wire) > MAX_WIRE:
            while byte != b"\x00":
                byte = serial_port.read(1)
                if not byte:
                    return None
            raise ValueError("DTAPI wire frame exceeds limit")
        if byte == b"\x00":
            return decode_frame(bytes(wire))


def _write_frame(serial_port: BinaryIO, frame: Frame) -> None:
    serial_port.write(encode_frame(frame))
    if hasattr(serial_port, "flush"):
        serial_port.flush()


def _nak_code(error: Exception) -> int:
    if isinstance(error, FileNotFoundError):
        return NAK_NOT_FOUND
    if isinstance(error, FileExistsError):
        return NAK_EXISTS
    if isinstance(error, PathViolationError):
        return NAK_INVALID
    if isinstance(error, ValueError):
        return NAK_TOO_LARGE if "8 MiB" in str(error) else NAK_INVALID_SIZE
    if isinstance(error, IsADirectoryError):
        return NAK_IS_DIRECTORY
    return NAK_INVALID


class DTAPISerialServer:
    def __init__(self, serial_port: BinaryIO, store: FileStore):
        self.serial_port = serial_port
        self.store = store

    def serve_forever(self, stop_event=None) -> None:
        command = bytearray()
        while stop_event is None or not stop_event.is_set():
            byte = self.serial_port.read(1)
            if not byte:
                continue
            if byte == b"\r":
                if bytes(command) == HANDSHAKE[:-1]:
                    _write_frame(self.serial_port, Frame(OP_ACK))
                    self._serve_session(stop_event)
                command.clear()
            elif byte in (b"\n",):
                command.clear()
            elif len(command) < len(HANDSHAKE) and byte[0] >= 0x20:
                command.extend(byte)
            else:
                command.clear()

    def _serve_session(self, stop_event=None) -> None:
        upload: UploadTransaction | None = None
        expected_upload_size = 0
        expected_upload_sequence = 1
        while stop_event is None or not stop_event.is_set():
            try:
                request = _read_frame(self.serial_port)
            except ValueError:
                _write_frame(self.serial_port, Frame(OP_NAK, payload=bytes([NAK_BAD_FRAME])))
                continue
            if request is None:
                continue
            if request.operation == OP_ABORT:
                if upload is not None:
                    upload.abort()
                _write_frame(
                    self.serial_port,
                    Frame(OP_ACK, request.sequence, request.offset),
                )
                return
            try:
                if request.operation == OP_LIST:
                    self._list_directory(request)
                elif request.operation == OP_STAT:
                    self._stat_path(request)
                elif request.operation == OP_MKDIR:
                    self._make_directory(request)
                elif request.operation == OP_DELETE:
                    self._delete_file(request)
                elif request.operation == OP_GET:
                    self._get_file(request)
                elif request.operation == OP_PUT_BEGIN:
                    if upload is not None:
                        raise RuntimeError("upload is already active")
                    upload, expected_upload_size = self._put_begin(request)
                    expected_upload_sequence = 1
                elif request.operation == OP_PUT_DATA:
                    if upload is None:
                        raise RuntimeError("upload is not active")
                    self._put_data(request, upload, expected_upload_sequence)
                    expected_upload_sequence = (expected_upload_sequence + 1) & 0xFFFF
                elif request.operation == OP_PUT_END:
                    if upload is None:
                        raise RuntimeError("upload is not active")
                    self._put_end(
                        request, upload, expected_upload_size,
                        expected_upload_sequence,
                    )
                    upload = None
                else:
                    raise ValueError("unsupported DTAPI operation")
            except Exception as error:
                LOG.debug("DTAPI request rejected: %s", error)
                _write_frame(
                    self.serial_port,
                    Frame(
                        OP_NAK,
                        request.sequence,
                        request.offset,
                        bytes([NAK_STATE if isinstance(error, RuntimeError) else _nak_code(error)]),
                    ),
                )
        if upload is not None:
            upload.abort()

    def _list_directory(self, request: Frame) -> None:
        path = request.payload.decode("utf-8", "strict")
        entries = self.store.list_directory(path)
        if request.offset > 0xFFFFFFFF:
            raise ValueError("directory offset exceeds DTAPI range")
        end = request.offset + min(
            max(0, len(entries) - request.offset), LIST_PAGE_SIZE + 1
        )
        for index in range(request.offset, end):
            entry = entries[index]
            payload = bytes([0x10 if entry.is_directory else 0])
            payload += struct.pack("<I", entry.size)
            payload += entry.name.encode("utf-8")
            sequence = (request.sequence + index - request.offset) & 0xFFFF
            self._send_data_wait_ack(Frame(OP_DATA, sequence, index, payload))
        next_index = end
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, next_index),
        )

    def _stat_path(self, request: Frame) -> None:
        path = request.payload.decode("utf-8", "strict")
        entry = self.store.stat_path(path)
        flags = 0x10 if entry.is_directory else 0
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, entry.size, bytes([flags])),
        )

    def _delete_file(self, request: Frame) -> None:
        if request.sequence != 1 or request.offset != 0:
            raise RuntimeError("delete sequence or offset is invalid")
        path = request.payload.decode("utf-8", "strict")
        self.store.delete_file(path)
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, request.offset),
        )

    def _make_directory(self, request: Frame) -> None:
        if request.sequence != 1 or request.offset != 0:
            raise RuntimeError("mkdir sequence or offset is invalid")
        path = request.payload.decode("utf-8", "strict")
        self.store.create_directory(path)
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, request.offset),
        )

    def _get_file(self, request: Frame) -> None:
        path = request.payload.decode("utf-8", "strict")
        data = self.store.read_file(path)
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, len(data), b"\x00"),
        )
        sequence = (request.sequence + 1) & 0xFFFF
        offset = 0
        while offset < len(data):
            chunk = data[offset:offset + MAX_PAYLOAD]
            self._send_data_wait_ack(Frame(OP_DATA, sequence, offset, chunk))
            offset += len(chunk)
            sequence = (sequence + 1) & 0xFFFF
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, sequence, len(data)),
        )

    def _put_begin(self, request: Frame) -> tuple[UploadTransaction, int]:
        if len(request.payload) < 2 or request.payload[0] not in (0, 1):
            raise ValueError("invalid upload begin payload")
        if request.offset > MAX_FILE_SIZE:
            raise ValueError("upload exceeds the 8 MiB transfer limit")
        path = request.payload[1:].decode("utf-8", "strict")
        upload = self.store.begin_upload(path, request.offset, bool(request.payload[0]))
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, request.offset),
        )
        return upload, request.offset

    def _put_data(self, request: Frame, upload: UploadTransaction,
                  expected_sequence: int) -> None:
        if request.sequence != expected_sequence:
            raise RuntimeError("upload sequence is invalid")
        upload.write(request.payload, request.offset)
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, request.offset),
        )

    def _put_end(self, request: Frame, upload: UploadTransaction,
                 expected_size: int, expected_sequence: int) -> None:
        if (request.sequence != expected_sequence or request.offset != expected_size
                or upload.written != expected_size):
            raise ValueError("upload end offset does not match declared size")
        upload.finish()
        _write_frame(
            self.serial_port,
            Frame(OP_ACK, request.sequence, request.offset),
        )

    def _wait_ack(self, sequence: int, offset: int) -> Frame:
        while True:
            try:
                response = _read_frame(self.serial_port)
            except ValueError:
                _write_frame(
                    self.serial_port,
                    Frame(OP_NAK, sequence, offset, bytes([NAK_BAD_FRAME])),
                )
                continue
            if response is None:
                continue
            if (response.operation not in (OP_ACK, OP_NAK)
                    or response.sequence != sequence or response.offset != offset):
                return Frame(OP_NAK, sequence, offset, bytes([NAK_STATE]))
            if ((response.operation == OP_ACK and response.payload)
                    or (response.operation == OP_NAK and len(response.payload) != 1)):
                return Frame(OP_NAK, sequence, offset, bytes([NAK_STATE]))
            return response

    def _send_data_wait_ack(self, frame: Frame) -> None:
        for attempt in range(4):
            _write_frame(self.serial_port, frame)
            response = self._wait_ack(frame.sequence, frame.offset)
            if response.operation == OP_ACK:
                return
            if response.payload != bytes([NAK_BAD_FRAME]) or attempt == 3:
                raise RuntimeError("DTAPI data frame was not acknowledged")


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Serve local sdcard files over DTAPI UART")
    parser.add_argument("--port", required=True, help="serial port, for example /dev/ttyUSB0")
    parser.add_argument("--baud-rate", type=int, default=921600)
    parser.add_argument("--root", type=Path, default=FileStore.default_root())
    args = parser.parse_args(argv)
    if args.baud_rate <= 0:
        parser.error("--baud-rate must be positive")
    return args


def main(argv: list[str] | None = None) -> int:
    args = _parse_args(argv)
    try:
        import serial
    except ImportError:
        print(
            "pyserial is required; install tools/dtapi_server/requirements.txt",
            file=sys.stderr,
        )
        return 2
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    store = FileStore(args.root)
    LOG.info("Serving %s on %s at %d baud", store.root, args.port, args.baud_rate)
    with serial.Serial(args.port, args.baud_rate, timeout=0.1, write_timeout=2) as port:
        DTAPISerialServer(port, store).serve_forever()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())