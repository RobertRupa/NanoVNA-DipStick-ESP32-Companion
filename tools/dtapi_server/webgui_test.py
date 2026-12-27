"""Loopback WebGUI/API harness backed by the local DTAPI serial peer."""

import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import logging
import os
from pathlib import Path
import pty
import secrets
import select
import struct
import threading
import time
import tty
from urllib.parse import parse_qs, unquote, urlsplit

from tools.build_webgui import build_webgui

from .protocol import (
    MAX_PAYLOAD,
    MAX_WIRE,
    NAK_EXISTS,
    NAK_INVALID,
    NAK_INVALID_SIZE,
    NAK_IS_DIRECTORY,
    NAK_NOT_FOUND,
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
    Frame,
    decode_frame,
    encode_frame,
    validate_path,
)
from .server import DTAPISerialServer, HANDSHAKE
from .store import MAX_FILE_SIZE, FileStore


LOG = logging.getLogger("dtapi_webgui_test")
REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
WEBGUI_PATH = REPOSITORY_ROOT / "main" / "webgui.html"
WEBGUI_SOURCE_DIR = REPOSITORY_ROOT / "main" / "webgui"
EMBEDDED_WIKI_ROOT = REPOSITORY_ROOT / "docs" / "wiki"
HTTP_BODY_LIMIT = MAX_FILE_SIZE
LIST_PAGE_SIZE = 100
APP_CATALOG_FORMAT = "dipstick-app-catalog-v1"
APP_CONTENT_TYPES = {
    "css": "text/css; charset=utf-8",
    "gif": "image/gif",
    "htm": "text/html; charset=utf-8",
    "html": "text/html; charset=utf-8",
    "ico": "image/x-icon",
    "jpeg": "image/jpeg",
    "jpg": "image/jpeg",
    "js": "application/javascript; charset=utf-8",
    "json": "application/json; charset=utf-8",
    "mjs": "application/javascript; charset=utf-8",
    "png": "image/png",
    "svg": "image/svg+xml",
    "webp": "image/webp",
}


class DTAPIRequestError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
        self.status = status


class _PtyPort:
    def __init__(self, descriptor: int, timeout: float = 0.1):
        self.descriptor = descriptor
        self.timeout = timeout

    def read(self, size: int = 1) -> bytes:
        ready, _, _ = select.select([self.descriptor], [], [], self.timeout)
        if not ready:
            return b""
        try:
            return os.read(self.descriptor, size)
        except OSError:
            return b""

    def write(self, data: bytes) -> int:
        written = 0
        while written < len(data):
            written += os.write(self.descriptor, data[written:])
        return written

    def flush(self) -> None:
        pass


def _read_frame(port: _PtyPort, timeout: float = 5.0) -> Frame:
    deadline = time.monotonic() + timeout
    wire = bytearray()
    while time.monotonic() < deadline:
        byte = port.read(1)
        if not byte:
            continue
        wire.extend(byte)
        if len(wire) > MAX_WIRE:
            raise DTAPIRequestError(502, "DTAPI frame exceeds its wire limit")
        if byte == b"\x00":
            try:
                return decode_frame(bytes(wire))
            except ValueError as error:
                raise DTAPIRequestError(502, "Invalid DTAPI response frame") from error
    raise DTAPIRequestError(504, "Timed out waiting for the DTAPI peer")


class DTAPIClient:
    """Minimal host-side DTAPI client for the REST smoke-test adapter."""

    def __init__(self, port: _PtyPort):
        self.port = port
        self.lock = threading.Lock()

    def _write_frame(self, frame: Frame) -> None:
        self.port.write(encode_frame(frame))
        self.port.flush()

    def _begin(self) -> None:
        self.port.write(HANDSHAKE)
        self.port.flush()
        response = _read_frame(self.port)
        if response.operation != OP_ACK:
            raise DTAPIRequestError(502, "DTAPI peer rejected the file-service handshake")

    def _end(self, sequence: int, offset: int) -> None:
        self._write_frame(Frame(OP_ABORT, sequence, offset))
        response = _read_frame(self.port)
        if response != Frame(OP_ACK, sequence, offset):
            raise DTAPIRequestError(502, "DTAPI session did not close cleanly")

    def _raise_nak(self, response: Frame) -> None:
        code = response.payload[0] if len(response.payload) == 1 else NAK_INVALID
        status, message = {
            NAK_INVALID: (400, "Invalid DTAPI path or request"),
            NAK_INVALID_SIZE: (400, "Invalid DTAPI transfer size"),
            NAK_NOT_FOUND: (404, "SD file was not found"),
            NAK_EXISTS: (409, "SD file already exists"),
            NAK_TOO_LARGE: (413, "SD transfers are limited to 8 MiB"),
            NAK_IS_DIRECTORY: (409, "The requested path is a directory"),
        }.get(code, (502, f"DTAPI peer rejected the request (NAK {code})"))
        raise DTAPIRequestError(status, message)

    def list_files(self, path: str, offset: int) -> dict:
        encoded_path = validate_path(path, allow_root=True).encode("utf-8")
        if not 0 <= offset <= 0xFFFFFFFF:
            raise DTAPIRequestError(400, "Invalid SD listing offset")
        with self.lock:
            self._begin()
            self._write_frame(Frame(OP_LIST, 0, offset, encoded_path))
            entries = []
            try:
                while True:
                    response = _read_frame(self.port)
                    if response.operation == OP_NAK:
                        self._raise_nak(response)
                    if response.operation == OP_ACK:
                        if response.sequence != 0:
                            raise DTAPIRequestError(502, "Invalid DTAPI listing completion")
                        end_offset = response.offset
                        break
                    if response.operation != OP_DATA or len(response.payload) < 5:
                        raise DTAPIRequestError(502, "Invalid DTAPI directory entry")
                    flags = response.payload[0]
                    size = struct.unpack_from("<I", response.payload, 1)[0]
                    try:
                        name = response.payload[5:].decode("utf-8", "strict")
                    except UnicodeDecodeError as error:
                        raise DTAPIRequestError(502, "DTAPI entry name is not UTF-8") from error
                    entries.append({
                        "name": name,
                        "size": size,
                        "directory": bool(flags & 0x10),
                    })
                    self._write_frame(Frame(OP_ACK, response.sequence, response.offset))
                more = len(entries) > LIST_PAGE_SIZE
                visible_entries = entries[:LIST_PAGE_SIZE]
                next_offset = offset + len(visible_entries) if more else end_offset
                self._end(0, end_offset)
                return {
                    "entries": visible_entries,
                    "path": path,
                    "offset": offset,
                    "next_offset": next_offset,
                    "complete": not more,
                }
            except Exception:
                self._end(0, offset)
                raise

    def download_file(self, path: str) -> bytes:
        encoded_path = validate_path(path).encode("utf-8")
        with self.lock:
            self._begin()
            self._write_frame(Frame(OP_GET, 1, 0, encoded_path))
            try:
                response = _read_frame(self.port)
                if response.operation == OP_NAK:
                    self._raise_nak(response)
                if response.operation != OP_ACK or response.sequence != 1 or response.payload != b"\x00":
                    raise DTAPIRequestError(502, "Invalid DTAPI file metadata")
                file_size = response.offset
                if file_size > MAX_FILE_SIZE:
                    raise DTAPIRequestError(413, "SD transfers are limited to 8 MiB")
                result = bytearray()
                sequence = 2
                while len(result) < file_size:
                    data = _read_frame(self.port)
                    if data.operation == OP_NAK:
                        self._raise_nak(data)
                    if (data.operation != OP_DATA or data.sequence != sequence or
                            data.offset != len(result) or not data.payload or
                            len(data.payload) > file_size - len(result)):
                        raise DTAPIRequestError(502, "Invalid DTAPI file data")
                    result.extend(data.payload)
                    self._write_frame(Frame(OP_ACK, data.sequence, data.offset))
                    sequence = (sequence + 1) & 0xFFFF
                complete = _read_frame(self.port)
                if complete != Frame(OP_ACK, sequence, file_size):
                    if complete.operation == OP_NAK:
                        self._raise_nak(complete)
                    raise DTAPIRequestError(502, "Invalid DTAPI file completion")
                self._end((sequence + 1) & 0xFFFF, file_size)
                return bytes(result)
            except Exception:
                self._end(1, 0)
                raise

    def upload_file(self, path: str, data: bytes, overwrite: bool) -> None:
        encoded_path = validate_path(path).encode("utf-8")
        if len(data) > MAX_FILE_SIZE:
            raise DTAPIRequestError(413, "SD transfers are limited to 8 MiB")
        with self.lock:
            self._begin()
            try:
                self._write_frame(Frame(OP_PUT_BEGIN, 0, len(data), bytes([int(overwrite)]) + encoded_path))
                response = _read_frame(self.port)
                if response.operation == OP_NAK:
                    self._raise_nak(response)
                if response != Frame(OP_ACK, 0, len(data)):
                    raise DTAPIRequestError(502, "Invalid DTAPI upload acknowledgement")
                offset = 0
                sequence = 1
                while offset < len(data):
                    chunk = data[offset:offset + MAX_PAYLOAD]
                    self._write_frame(Frame(OP_PUT_DATA, sequence, offset, chunk))
                    response = _read_frame(self.port)
                    if response.operation == OP_NAK:
                        self._raise_nak(response)
                    if response != Frame(OP_ACK, sequence, offset):
                        raise DTAPIRequestError(502, "Invalid DTAPI upload data acknowledgement")
                    offset += len(chunk)
                    sequence = (sequence + 1) & 0xFFFF
                self._write_frame(Frame(OP_PUT_END, sequence, len(data)))
                response = _read_frame(self.port)
                if response.operation == OP_NAK:
                    self._raise_nak(response)
                if response != Frame(OP_ACK, sequence, len(data)):
                    raise DTAPIRequestError(502, "Invalid DTAPI upload completion")
                self._end((sequence + 1) & 0xFFFF, len(data))
            except Exception:
                self._end(0, 0)
                raise

    def delete_file(self, path: str) -> None:
        encoded_path = validate_path(path).encode("utf-8")
        with self.lock:
            self._begin()
            try:
                self._write_frame(Frame(OP_DELETE, 1, 0, encoded_path))
                response = _read_frame(self.port)
                if response.operation == OP_NAK:
                    self._raise_nak(response)
                if response != Frame(OP_ACK, 1, 0):
                    raise DTAPIRequestError(502, "Invalid DTAPI delete acknowledgement")
                self._end(2, 0)
            except Exception:
                self._end(1, 0)
                raise

    def create_directory(self, path: str) -> None:
        encoded_path = validate_path(path).encode("utf-8")
        with self.lock:
            self._begin()
            try:
                self._write_frame(Frame(OP_MKDIR, 1, 0, encoded_path))
                response = _read_frame(self.port)
                if response.operation == OP_NAK:
                    self._raise_nak(response)
                if response != Frame(OP_ACK, 1, 0):
                    raise DTAPIRequestError(502, "Invalid DTAPI mkdir acknowledgement")
                self._end(2, 0)
            except Exception:
                self._end(1, 0)
                raise


class LoopbackDTAPIPeer:
    def __init__(self, root: Path | str):
        store = FileStore(root)
        master, slave = pty.openpty()
        tty.setraw(master)
        tty.setraw(slave)
        self.master = master
        self.slave = slave
        self.stop_event = threading.Event()
        self.server = DTAPISerialServer(_PtyPort(slave), store)
        self.thread = threading.Thread(
            target=self.server.serve_forever,
            args=(self.stop_event,),
            daemon=True,
        )
        self.client = DTAPIClient(_PtyPort(master, timeout=0.1))
        self.thread.start()

    def close(self) -> None:
        self.stop_event.set()
        self.thread.join(timeout=2)
        os.close(self.master)
        os.close(self.slave)


class WebGUITestHTTPServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, address: tuple[str, int], root: Path | str,
                 username: str = "dipstick", password: str = "dipstick"):
        if address[0] not in ("127.0.0.1", "::1", "localhost"):
            raise ValueError("The local WebGUI test server must bind to loopback")
        super().__init__(address, WebGUITestRequestHandler)
        self.peer = LoopbackDTAPIPeer(root)
        self.username = username
        self.password = password
        self.auth_token = secrets.token_hex(16)
        self.app_capabilities: dict[str, tuple[str, float]] = {}
        self.webgui_html = build_webgui(WEBGUI_PATH, WEBGUI_SOURCE_DIR).encode("utf-8")

    def server_close(self) -> None:
        super().server_close()
        self.peer.close()


class WebGUITestRequestHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, format_string: str, *args) -> None:
        LOG.info("%s - %s", self.client_address[0], format_string % args)

    def _send(self, status: int, body: bytes, content_type: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        if urlsplit(self.path).path.startswith(("/api/v1/app-resources/", "/api/v1/app-access/")):
            self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _json(self, status: int, payload: dict) -> None:
        self._send(status, json.dumps(payload).encode("utf-8"), "application/json")

    def _error(self, status: int, message: str) -> None:
        self._json(status, {"error": message})

    def _body(self, limit: int = HTTP_BODY_LIMIT) -> bytes:
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError as error:
            raise DTAPIRequestError(400, "Invalid Content-Length") from error
        if length < 0:
            raise DTAPIRequestError(400, "Invalid Content-Length")
        if length > limit:
            raise DTAPIRequestError(413, "Request body exceeds the 8 MiB limit")
        body = self.rfile.read(length)
        if len(body) != length:
            raise DTAPIRequestError(400, "Request body was incomplete")
        return body

    def _json_body(self) -> dict:
        try:
            value = json.loads(self._body(4096))
        except (json.JSONDecodeError, UnicodeDecodeError) as error:
            raise DTAPIRequestError(400, "Invalid JSON body") from error
        if not isinstance(value, dict):
            raise DTAPIRequestError(400, "JSON body must be an object")
        return value

    def _query(self) -> dict[str, list[str]]:
        return parse_qs(urlsplit(self.path).query, keep_blank_values=True, strict_parsing=False)

    def _query_value(self, name: str, default: str | None = None) -> str | None:
        values = self._query().get(name)
        if values is None:
            return default
        if len(values) != 1:
            raise DTAPIRequestError(400, f"Query parameter {name} must appear once")
        return values[0]

    def _authorized(self) -> bool:
        return self.headers.get("Authorization") == f"Bearer {self.server.auth_token}"

    def _require_authorization(self) -> bool:
        if self._authorized():
            return True
        self.send_response(401)
        self.send_header("WWW-Authenticate", "Bearer")
        self.send_header("Content-Type", "application/json")
        payload = json.dumps({"error": "unauthorized"}).encode("utf-8")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(payload)
        return False

    def _path(self, required: bool = True) -> str:
        path = self._query_value("path", "")
        if path is None or (required and not path):
            raise DTAPIRequestError(400, "A valid SD file path is required")
        try:
            return validate_path(path, allow_root=not required)
        except ValueError as error:
            raise DTAPIRequestError(400, str(error)) from error

    def _app_manifest(self, app_id: str) -> dict | None:
        try:
            app_path = validate_path(f"companion/apps/{app_id}")
            manifest_path = validate_path(f"{app_path}/manifest.json")
            raw_manifest = self.server.peer.client.download_file(manifest_path)
        except DTAPIRequestError as error:
            if error.status == 404:
                return None
            raise
        try:
            manifest = json.loads(raw_manifest.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError, ValueError):
            return None
        if not isinstance(manifest, dict):
            return None

        def text_field(name: str, maximum: int) -> str | None:
            value = manifest.get(name)
            if not isinstance(value, str) or not value:
                return None
            try:
                if len(value.encode("utf-8")) > maximum:
                    return None
            except UnicodeEncodeError:
                return None
            if any(ord(character) < 0x20 or ord(character) == 0x7F for character in value):
                return None
            return value

        if (manifest.get("format") != "dipstick-app-v1" or
                text_field("name", 80) is None or
                text_field("version", 32) is None or
                text_field("description", 256) is None or
                type(manifest.get("requiresLogin")) is not bool):
            return None
        entry = text_field("entry", 126)
        thumbnail = text_field("thumbnail", 126)
        if entry is None or thumbnail is None:
            return None
        try:
            validate_path(entry)
            validate_path(thumbnail)
        except ValueError:
            return None
        entry_type = APP_CONTENT_TYPES.get(entry.rsplit(".", 1)[-1].lower())
        thumbnail_type = APP_CONTENT_TYPES.get(thumbnail.rsplit(".", 1)[-1].lower())
        if entry_type != "text/html; charset=utf-8" or not thumbnail_type or not thumbnail_type.startswith("image/"):
            return None
        if "gitUrl" in manifest:
            git_url = manifest["gitUrl"]
            try:
                git_url_length = len(git_url.encode("utf-8")) if isinstance(git_url, str) else 0
            except UnicodeEncodeError:
                return None
            if (not isinstance(git_url, str) or not git_url.startswith(("http://", "https://")) or
                    git_url_length == 0 or git_url_length > 256 or
                    any(ord(character) < 0x20 or ord(character) == 0x7F for character in git_url)):
                return None
        return manifest

    def _app_catalog_ids(self) -> list[str]:
        try:
            raw_catalog = self.server.peer.client.download_file(
                validate_path("companion/apps/manifest.json")
            )
        except DTAPIRequestError as error:
            if error.status == 404:
                return []
            raise
        if len(raw_catalog) > 4096:
            raise DTAPIRequestError(502, "The SD application catalog is invalid")
        try:
            catalog = json.loads(raw_catalog.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError, ValueError) as error:
            raise DTAPIRequestError(502, "The SD application catalog is invalid") from error
        if (not isinstance(catalog, dict) or
                catalog.get("format") != APP_CATALOG_FORMAT or
                not isinstance(catalog.get("apps"), list) or
                len(catalog["apps"]) > 64):
            raise DTAPIRequestError(502, "The SD application catalog is invalid")

        app_ids = []
        for item in catalog["apps"]:
            if not isinstance(item, dict) or set(item) != {"id", "gitUrl"}:
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            app_id = item["id"]
            git_url = item["gitUrl"]
            if not isinstance(app_id, str):
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            if any(ord(character) < 0x20 or ord(character) == 0x7F for character in app_id):
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            try:
                validate_path(app_id)
            except ValueError as error:
                raise DTAPIRequestError(502, "The SD application catalog is invalid") from error
            if "/" in app_id or app_id in app_ids:
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            if not isinstance(git_url, str):
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            if any(ord(character) < 0x20 or ord(character) == 0x7F for character in git_url):
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            try:
                parsed_url = urlsplit(git_url)
                git_url_length = len(git_url.encode("utf-8"))
            except UnicodeEncodeError as error:
                raise DTAPIRequestError(502, "The SD application catalog is invalid") from error
            except ValueError as error:
                raise DTAPIRequestError(502, "The SD application catalog is invalid") from error
            path_parts = parsed_url.path.split("/")
            if (parsed_url.scheme != "https" or parsed_url.netloc != "github.com" or
                    parsed_url.query or parsed_url.fragment or len(path_parts) != 3 or
                    not path_parts[1] or not path_parts[2] or git_url_length == 0 or
                    git_url_length > 256):
                raise DTAPIRequestError(502, "The SD application catalog is invalid")
            app_ids.append(app_id)
        return app_ids

    def _app_catalog(self) -> dict:
        app_ids = self._app_catalog_ids()
        apps = []
        authorized = self._authorized()
        for app_id in app_ids:
            try:
                validate_path(app_id)
            except ValueError:
                continue
            if "/" in app_id:
                continue
            manifest = self._app_manifest(app_id)
            if manifest is None or (manifest["requiresLogin"] and not authorized):
                continue
            app = {
                "id": app_id,
                "name": manifest["name"],
                "version": manifest["version"],
                "description": manifest["description"],
                "entry": manifest["entry"],
                "thumbnail": manifest["thumbnail"],
                "requiresLogin": manifest["requiresLogin"],
            }
            if "gitUrl" in manifest:
                app["gitUrl"] = manifest["gitUrl"]
            apps.append(app)
        return {"apps": apps}

    def _serve_app_resource(self, route: str) -> None:
        uses_capability = route.startswith("/api/v1/app-access/")
        prefix = "/api/v1/app-access/" if uses_capability else "/api/v1/app-resources/"
        encoded_path = route.removeprefix(prefix)
        try:
            if any(encoded_path[index] == "%" and
                   (index + 2 >= len(encoded_path) or
                    any(character not in "0123456789abcdefABCDEF"
                        for character in encoded_path[index + 1:index + 3]))
                   for index in range(len(encoded_path))):
                raise ValueError("Invalid percent encoding")
            relative = unquote(encoded_path, errors="strict")
            if uses_capability:
                capability, app_id, resource = relative.split("/", 2)
                if len(capability) != 32 or any(character not in "0123456789abcdef" for character in capability):
                    raise ValueError("Invalid application capability")
            else:
                app_id, resource = relative.split("/", 1)
            validate_path(app_id)
            validate_path(resource)
            if "/" in app_id:
                raise ValueError("app id must be one path component")
            sd_path = validate_path(f"companion/apps/{app_id}/{resource}")
        except (UnicodeDecodeError, ValueError):
            raise DTAPIRequestError(400, "Invalid application id or resource path")
        content_type = APP_CONTENT_TYPES.get(resource.rsplit(".", 1)[-1].lower())
        if content_type is None:
            raise DTAPIRequestError(415, "Unsupported application resource type")
        manifest = self._app_manifest(app_id)
        if manifest is None:
            raise DTAPIRequestError(404, "Application was not found or has an invalid manifest")
        if uses_capability:
            grant = self.server.app_capabilities.get(capability)
            if (not manifest["requiresLogin"] or grant is None or
                    grant[0] != app_id or grant[1] <= time.monotonic()):
                self.server.app_capabilities.pop(capability, None)
                raise DTAPIRequestError(401, "Invalid or expired application capability")
        elif manifest["requiresLogin"] and not self._authorized():
            self._require_authorization()
            return
        try:
            data = self.server.peer.client.download_file(sd_path)
        except DTAPIRequestError:
            raise
        self._send(200, data, content_type)

    def _handle_request(self, operation) -> None:
        try:
            operation()
        except DTAPIRequestError as error:
            self._error(error.status, str(error))
        except (OSError, ValueError) as error:
            self._error(400, str(error))
        except Exception:
            LOG.exception("Local WebGUI test request failed")
            self._error(500, "Local WebGUI test adapter failed")

    def _serve_embedded_wiki(self, route: str) -> None:
        resource = route.removeprefix("/wiki").lstrip("/") or "index.html"
        try:
            resource = validate_path(unquote(resource, errors="strict"))
            wiki_root = EMBEDDED_WIKI_ROOT.resolve()
            file_path = (wiki_root / resource).resolve()
            file_path.relative_to(wiki_root)
        except (UnicodeDecodeError, ValueError) as error:
            raise DTAPIRequestError(400, "Invalid embedded wiki path") from error
        if not file_path.is_file():
            raise DTAPIRequestError(404, "Embedded wiki resource was not found")
        content_type = APP_CONTENT_TYPES.get(file_path.suffix.lstrip(".").lower())
        if content_type is None:
            raise DTAPIRequestError(415, "Unsupported embedded wiki resource type")
        self._send(200, file_path.read_bytes(), content_type)

    def do_GET(self) -> None:
        def handle() -> None:
            route = urlsplit(self.path).path
            if route == "/":
                self._send(200, self.server.webgui_html, "text/html; charset=utf-8")
                return
            if route == "/dipdesk" or route.startswith("/dipdesk/"):
                self._error(404, "DipDesk is available only as an SD card application")
                return
            if route == "/wiki" or route.startswith("/wiki/"):
                self._serve_embedded_wiki(route)
                return
            if route == "/api/v1/status":
                self._json(200, {
                    "device": "Local DTAPI WebGUI test",
                    "target": "local-test",
                    "version": "local",
                    "credentials_default": False,
                })
                return
            if route == "/favicon.ico":
                self._error(404, "Not found")
                return
            if route == "/api/v1/apps":
                self._json(200, self._app_catalog())
                return
            if route.startswith("/api/v1/app-resources/"):
                self._serve_app_resource(route)
                return
            if route.startswith("/api/v1/app-access/"):
                self._serve_app_resource(route)
                return
            if not self._require_authorization():
                return
            if route == "/api/v1/sd/files":
                path = self._path(required=False)
                raw_offset = self._query_value("offset", "0")
                try:
                    offset = int(raw_offset)
                except (TypeError, ValueError) as error:
                    raise DTAPIRequestError(400, "Invalid SD listing offset") from error
                self._json(200, self.server.peer.client.list_files(path, offset))
                return
            if route == "/api/v1/sd/file":
                path = self._path()
                data = self.server.peer.client.download_file(path)
                self._send(200, data, "application/octet-stream")
                return
            static_responses = {
                "/api/v1/wifi/status": {
                    "state": "ap", "connected": False, "configured": False,
                    "ssid": "", "ip": "",
                },
                "/api/v1/serial/settings": {
                    "uart_baud": 921600, "usb_enabled": False,
                    "tcp_enabled": False, "tcp_port": 3333,
                    "tcp_auth_required": True,
                },
                "/api/v1/mcp/settings": {
                    "enabled": False, "allowed_origins": "", "key_configured": False,
                },
                "/api/v1/serial/console": {"cursor": 0, "data": ""},
                "/api/v1/capabilities": {
                    "state": "ready", "name": "Local DTAPI test peer",
                    "features": {"scan": True, "tune": True, "filter": True, "chart": True},
                    "bands": [{
                        "id": 1, "name": "Local test band", "low_hz": 1000000,
                        "high_hz": 2000000,
                    }],
                    "regions": [{"id": 1, "name": "Local test region"}],
                    "modes": [{"id": 1, "name": "Local test mode"}],
                    "selected": {
                        "band_id": 1, "region_id": 1, "mode_id": 1,
                        "target_hz": 1500000,
                    },
                    "advanced": [],
                },
                "/api/v1/calibration": {
                    "active": False, "complete": False, "start_hz": 1000000,
                    "stop_hz": 2000000, "step": 0, "flags": 0,
                },
                "/api/v1/results": {"results": []},
            }
            if route in static_responses:
                self._json(200, static_responses[route])
                return
            self._error(404, "This endpoint is not implemented by the local DTAPI test adapter")

        self._handle_request(handle)

    def do_POST(self) -> None:
        def handle() -> None:
            route = urlsplit(self.path).path
            if route == "/api/v1/auth/login":
                body = self._json_body()
                if (body.get("username") != self.server.username or
                        body.get("password") != self.server.password):
                    raise DTAPIRequestError(401, "Invalid local test login")
                self._json(200, {"token": self.server.auth_token, "credentials_default": False})
                return
            if not self._require_authorization():
                return
            if route == "/api/v1/auth/logout":
                self._json(200, {"ok": True})
                return
            if route == "/api/v1/apps/access":
                body = self._json_body()
                app_id = body.get("appId")
                try:
                    if not isinstance(app_id, str) or "/" in app_id:
                        raise ValueError("Invalid application id")
                    validate_path(app_id)
                except ValueError as error:
                    raise DTAPIRequestError(400, "Invalid application id") from error
                manifest = self._app_manifest(app_id)
                if manifest is None:
                    raise DTAPIRequestError(404, "Application was not found or has an invalid manifest")
                if not manifest["requiresLogin"]:
                    raise DTAPIRequestError(400, "Public applications do not need a capability")
                now = time.monotonic()
                self.server.app_capabilities = {
                    token: grant for token, grant in self.server.app_capabilities.items()
                    if grant[1] > now
                }
                if len(self.server.app_capabilities) >= 8:
                    raise DTAPIRequestError(503, "Too many active application capabilities")
                capability = secrets.token_hex(16)
                self.server.app_capabilities[capability] = (app_id, now + 600)
                self._json(200, {"capability": capability, "expiresIn": 600})
                return
            if route == "/api/v1/sd/file":
                path = self._path()
                overwrite_value = self._query_value("overwrite", "false")
                if overwrite_value not in ("true", "false"):
                    raise DTAPIRequestError(400, "overwrite must be true or false")
                if self.headers.get_content_type() != "application/octet-stream":
                    raise DTAPIRequestError(415, "Upload Content-Type must be application/octet-stream")
                data = self._body()
                self.server.peer.client.upload_file(path, data, overwrite_value == "true")
                self._json(201 if overwrite_value == "false" else 200, {
                    "ok": True, "bytes": len(data), "overwritten": overwrite_value == "true",
                })
                return
            if route == "/api/v1/sd/directory":
                path = self._path()
                self.server.peer.client.create_directory(path)
                self._json(200, {"ok": True, "path": path})
                return
            self._error(404, "This endpoint is not implemented by the local DTAPI test adapter")

        self._handle_request(handle)

    def do_DELETE(self) -> None:
        def handle() -> None:
            if urlsplit(self.path).path != "/api/v1/sd/file":
                self._error(404, "Not found")
                return
            if not self._require_authorization():
                return
            path = self._path()
            if self._query_value("confirm") != "true":
                raise DTAPIRequestError(400, "confirm=true is required")
            self.server.peer.client.delete_file(path)
            self._json(200, {"ok": True, "path": path})

        self._handle_request(handle)


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run the WebGUI locally against an in-process DTAPI/1 peer"
    )
    parser.add_argument("--root", type=Path, default=FileStore.default_root())
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--username", default="dipstick")
    parser.add_argument("--password", default="dipstick")
    args = parser.parse_args(argv)
    if not 0 <= args.port <= 65535:
        parser.error("--port must be between 0 and 65535")
    return args


def main(argv: list[str] | None = None) -> int:
    args = _parse_args(argv)
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    try:
        server = WebGUITestHTTPServer(("127.0.0.1", args.port), args.root,
                                      args.username, args.password)
    except (OSError, ValueError) as error:
        LOG.error("Unable to start local WebGUI test server: %s", error)
        return 2
    LOG.info("Local test WebGUI: http://127.0.0.1:%d/", server.server_port)
    LOG.info("SD root: %s", FileStore(args.root).root)
    LOG.info("Login username: %s; password: [configured]", args.username)
    LOG.info("This loopback-only harness is not the ESP32 firmware REST implementation")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())