import os
import pty
import select
import sys
import tempfile
import threading
import time
import tty
import unittest
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from tools.dtapi_server.protocol import (
    MAX_PAYLOAD,
    OP_ABORT,
    OP_GET,
    OP_ACK,
    OP_DATA,
    OP_DELETE,
    OP_LIST,
    OP_MKDIR,
    OP_NAK,
    OP_PUT_BEGIN,
    OP_PUT_DATA,
    OP_PUT_END,
    OP_STAT,
    Frame,
    cobs_decode,
    cobs_encode,
    crc16,
    decode_frame,
    encode_frame,
    validate_path,
)
from tools.dtapi_server.store import (
    MAX_FILE_SIZE,
    FileStore,
    PathViolationError,
)
from tools.dtapi_server.server import DTAPISerialServer
from tools.dtapi_server.server import HANDSHAKE


class FrameSerial:
    def __init__(self, incoming=b""):
        self.incoming = bytearray(incoming)
        self.outgoing = bytearray()

    def read(self, size=1):
        result = bytes(self.incoming[:size])
        del self.incoming[:size]
        return result

    def write(self, data):
        self.outgoing.extend(data)
        return len(data)

    def flush(self):
        pass


class PtySerial:
    def __init__(self, descriptor, timeout=0.1):
        self.descriptor = descriptor
        self.timeout = timeout

    def read(self, size=1):
        ready, _, _ = select.select([self.descriptor], [], [], self.timeout)
        if not ready:
            return b""
        try:
            return os.read(self.descriptor, size)
        except OSError:
            return b""

    def write(self, data):
        written = 0
        while written < len(data):
            written += os.write(self.descriptor, data[written:])
        return written

    def flush(self):
        pass


def read_pty_frame(port, timeout=3):
    deadline = time.monotonic() + timeout
    wire = bytearray()
    while time.monotonic() < deadline:
        byte = port.read(1)
        if not byte:
            continue
        wire.extend(byte)
        if byte == b"\x00":
            return decode_frame(bytes(wire))
    raise TimeoutError("timed out waiting for a DTAPI frame")


class DTAPIProtocolTest(unittest.TestCase):
    def test_round_trips_frames_and_binary_payloads(self):
        for payload in (b"", b"\x00\x01\xff", bytes(range(MAX_PAYLOAD))):
            frame = Frame(OP_GET, 0x1234, 0x78563412, payload)
            self.assertEqual(decode_frame(encode_frame(frame)), frame)

    def test_cobs_and_crc_match_protocol_vectors(self):
        self.assertEqual(cobs_encode(b"\x11\x00\x22"), b"\x02\x11\x02\x22")
        self.assertEqual(cobs_decode(b"\x02\x11\x02\x22"), b"\x11\x00\x22")
        self.assertEqual(crc16(b"123456789"), 0x29B1)

    def test_listing_honors_offset_and_acknowledges_each_entry(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            for name in ("a", "b", "c", "d"):
                (root / name).write_bytes(name.encode())
            acknowledgements = b"".join(
                encode_frame(Frame(OP_ACK, 7 + index - 2, index))
                for index in (2, 3)
            )
            port = FrameSerial(acknowledgements)
            server = DTAPISerialServer(port, FileStore(root))

            server._list_directory(Frame(OP_LIST, 7, 2))

            responses = []
            wire = bytearray()
            for byte in port.outgoing:
                wire.append(byte)
                if byte == 0:
                    responses.append(decode_frame(bytes(wire)))
                    wire.clear()
            self.assertEqual(
                [(frame.operation, frame.sequence, frame.offset) for frame in responses],
                [(OP_DATA, 7, 2), (OP_DATA, 8, 3), (OP_ACK, 7, 4)],
            )

    def test_delete_operation_removes_file_and_acknowledges(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            target = root / "remove.bin"
            target.write_bytes(b"data")
            port = FrameSerial()
            server = DTAPISerialServer(port, FileStore(root))

            server._delete_file(Frame(OP_DELETE, 1, 0, b"remove.bin"))

            self.assertFalse(target.exists())
            self.assertEqual(decode_frame(bytes(port.outgoing)), Frame(OP_ACK, 1, 0))

    def test_mkdir_operation_creates_directory_and_is_idempotent(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            target = root / "new-directory"
            port = FrameSerial()
            server = DTAPISerialServer(port, FileStore(root))

            server._make_directory(Frame(OP_MKDIR, 1, 0, b"new-directory"))
            self.assertTrue(target.is_dir())
            self.assertEqual(decode_frame(bytes(port.outgoing)), Frame(OP_ACK, 1, 0))

            port.outgoing.clear()
            server._make_directory(Frame(OP_MKDIR, 1, 0, b"new-directory"))
            self.assertEqual(decode_frame(bytes(port.outgoing)), Frame(OP_ACK, 1, 0))

    def test_rejects_bad_crc_lengths_and_paths(self):
        wire = bytearray(encode_frame(Frame(OP_GET, payload=b"file")))
        wire[-3] ^= 0x01
        with self.assertRaisesRegex(ValueError, "CRC"):
            decode_frame(bytes(wire))
        with self.assertRaises(ValueError):
            Frame(OP_GET, payload=b"x" * (MAX_PAYLOAD + 1))
        for path in ("../outside", "dir/../outside", "/absolute", "a//b", "a\\b"):
            with self.subTest(path=path), self.assertRaises(ValueError):
                validate_path(path)
        with self.assertRaises(ValueError):
            validate_path("x" * 127)


class DTAPIFileStoreTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)
        self.root = Path(self.temporary_directory.name) / "sdcard"
        self.root.mkdir()
        self.store = FileStore(self.root)

    def test_lists_entries_with_offset_and_file_metadata(self):
        (self.root / "alpha.bin").write_bytes(b"abc")
        (self.root / "folder").mkdir()
        entries = self.store.list_directory()
        self.assertEqual(
            [(entry.name, entry.size, entry.is_directory) for entry in entries],
            [("alpha.bin", 3, False), ("folder", 0, True)],
        )
        self.assertEqual(self.store.list_directory("folder"), [])

    def test_upload_download_overwrite_and_delete(self):
        (self.root / "nested").mkdir()
        self.store.write_file("nested/file.bin", b"\x00new")
        self.assertEqual(self.store.read_file("nested/file.bin"), b"\x00new")
        with self.assertRaises(FileExistsError):
            self.store.write_file("nested/file.bin", b"replacement")
        self.store.write_file("nested/file.bin", b"replacement", overwrite=True)
        self.assertEqual(self.store.read_file("nested/file.bin"), b"replacement")
        self.store.delete_file("nested/file.bin")
        with self.assertRaises(FileNotFoundError):
            self.store.read_file("nested/file.bin")

    def test_create_directory_requires_parent_and_rejects_file_conflicts(self):
        (self.root / "parent").mkdir()
        self.assertTrue(self.store.create_directory("parent/child"))
        self.assertFalse(self.store.create_directory("parent/child"))
        (self.root / "parent" / "file").write_bytes(b"data")

        with self.assertRaises(FileNotFoundError):
            self.store.create_directory("missing/child")
        with self.assertRaises(FileExistsError):
            self.store.create_directory("parent/file")

    def test_rejects_traversal_outside_root_and_directory_deletion(self):
        outside = Path(self.temporary_directory.name) / "outside.txt"
        outside.write_text("protected")
        with self.assertRaises(PathViolationError):
            self.store.read_file("../outside.txt")
        link = self.root / "outside-link"
        try:
            link.symlink_to(outside)
        except (NotImplementedError, OSError):
            self.skipTest("symlink creation is unavailable")
        with self.assertRaises(PathViolationError):
            self.store.read_file("outside-link")
        (self.root / "directory").mkdir()
        with self.assertRaises(IsADirectoryError):
            self.store.delete_file("directory")
        self.assertEqual(outside.read_text(), "protected")

    def test_enforces_path_and_transfer_limits(self):
        with self.assertRaises(ValueError):
            self.store.write_file("large.bin", b"x" * (MAX_FILE_SIZE + 1))
        with self.assertRaises(PathViolationError):
            self.store.begin_upload("x" * 127, 0)
        (self.root / "large.bin").write_bytes(b"x" * (MAX_FILE_SIZE + 1))
        with self.assertRaisesRegex(ValueError, "8 MiB"):
            self.store.read_file("large.bin")

    def test_upload_abort_does_not_leave_partial_file(self):
        upload = self.store.begin_upload("partial.bin", 3)
        upload.write(b"a", 0)
        upload.abort()
        self.assertFalse((self.root / "partial.bin").exists())
        self.assertEqual(list(self.root.iterdir()), [])


class DTAPIPseudoTerminalTest(unittest.TestCase):
    def test_serial_handshake_list_get_put_delete_and_nak_flow(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            original = bytes(range(256)) + b"\x00seed"
            (root / "seed.bin").write_bytes(original)
            master, slave = pty.openpty()
            tty.setraw(master)
            tty.setraw(slave)
            client = PtySerial(master)
            stop_event = threading.Event()
            server = DTAPISerialServer(PtySerial(slave), FileStore(root))
            server_thread = threading.Thread(
                target=server.serve_forever,
                args=(stop_event,),
                daemon=True,
            )
            server_thread.start()

            def start_session():
                client.write(HANDSHAKE)
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK))

            def end_session(sequence, offset):
                client.write(encode_frame(Frame(OP_ABORT, sequence, offset)))
                self.assertEqual(
                    read_pty_frame(client), Frame(OP_ACK, sequence, offset)
                )

            try:
                start_session()
                client.write(encode_frame(Frame(OP_LIST)))
                entry = read_pty_frame(client)
                self.assertEqual(entry.operation, OP_DATA)
                self.assertEqual(entry.payload, b"\x00" + len(original).to_bytes(4, "little") + b"seed.bin")
                client.write(encode_frame(Frame(OP_NAK, entry.sequence, entry.offset, b"\x02")))
                self.assertEqual(read_pty_frame(client), entry)
                client.write(encode_frame(Frame(OP_ACK, entry.sequence, entry.offset)))
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK, 0, 1))
                end_session(0, 1)

                start_session()
                client.write(encode_frame(Frame(OP_STAT, 1, 0, b"seed.bin")))
                self.assertEqual(
                    read_pty_frame(client), Frame(OP_ACK, 1, len(original), b"\x00")
                )
                end_session(2, 0)

                start_session()
                client.write(encode_frame(Frame(OP_GET, 1, 0, b"seed.bin")))
                self.assertEqual(
                    read_pty_frame(client), Frame(OP_ACK, 1, len(original), b"\x00")
                )
                received = bytearray()
                sequence = 2
                while len(received) < len(original):
                    chunk = read_pty_frame(client)
                    expected = original[len(received):len(received) + 128]
                    self.assertEqual(chunk, Frame(OP_DATA, sequence, len(received), expected))
                    if not received:
                        client.write(encode_frame(Frame(OP_NAK, sequence, 0, b"\x02")))
                        self.assertEqual(read_pty_frame(client), chunk)
                    received.extend(chunk.payload)
                    client.write(encode_frame(Frame(OP_ACK, sequence, len(received) - len(chunk.payload))))
                    sequence = (sequence + 1) & 0xFFFF
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK, sequence, len(original)))
                self.assertEqual(received, original)
                end_session((sequence + 1) & 0xFFFF, len(original))

                uploaded = bytes(range(256)) + b"upload-tail"
                chunks = [uploaded[index:index + MAX_PAYLOAD]
                          for index in range(0, len(uploaded), MAX_PAYLOAD)]
                start_session()
                client.write(encode_frame(Frame(OP_PUT_BEGIN, 0, len(uploaded), b"\x00new.bin")))
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK, 0, len(uploaded)))
                offset = 0
                sequence = 1
                for chunk in chunks:
                    client.write(encode_frame(Frame(OP_PUT_DATA, sequence, offset, chunk)))
                    self.assertEqual(read_pty_frame(client), Frame(OP_ACK, sequence, offset))
                    offset += len(chunk)
                    sequence = (sequence + 1) & 0xFFFF
                client.write(encode_frame(Frame(OP_PUT_END, sequence, offset)))
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK, sequence, offset))
                end_session((sequence + 1) & 0xFFFF, offset)
                self.assertEqual((root / "new.bin").read_bytes(), uploaded)

                (root / "folder").mkdir()
                start_session()
                client.write(encode_frame(Frame(OP_MKDIR, 1, 0, b"folder/new")))
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK, 1, 0))
                end_session(2, 0)
                self.assertTrue((root / "folder" / "new").is_dir())

                start_session()
                client.write(encode_frame(Frame(OP_DELETE, 1, 0, b"new.bin")))
                self.assertEqual(read_pty_frame(client), Frame(OP_ACK, 1, 0))
                end_session(2, 0)
                self.assertFalse((root / "new.bin").exists())

                for path, nak_code in ((b"folder", 12), (b"missing.bin", 5), (b"../outside", 1)):
                    start_session()
                    client.write(encode_frame(Frame(OP_DELETE, 1, 0, path)))
                    self.assertEqual(
                        read_pty_frame(client), Frame(OP_NAK, 1, 0, bytes([nak_code]))
                    )
                    end_session(1, 0)
                self.assertTrue((root / "folder").is_dir())
            finally:
                stop_event.set()
                server_thread.join(timeout=2)
                os.close(master)
                os.close(slave)


if __name__ == "__main__":
    unittest.main()