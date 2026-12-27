#!/usr/bin/env python3

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
from pathlib import PurePosixPath
import sys
import time
from urllib.error import HTTPError, URLError
from urllib.parse import urlencode, urlsplit
from urllib.request import Request, urlopen


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SOURCE_DIR = REPOSITORY_ROOT / "sdcard"
MAX_FILE_SIZE = 8 * 1024 * 1024
MAX_PATH_BYTES = 126
DEFAULT_TIMEOUT = 360
DEFAULT_WEBGUI_PASSWORD = "dipstick"
MAX_BUSY_RETRIES = 2
BUSY_RETRY_DELAY_SECONDS = 2
RETRYABLE_BUSY_ERRORS = (
    "another nanovna operation is in progress",
    "sd file service is busy",
    "nanovna-h4 uart is busy",
)


class SDCardUpdateError(RuntimeError):
    pass


@dataclass(frozen=True)
class UploadFile:
    local_path: Path
    remote_path: str
    size: int


def validate_sd_path(path):
    try:
        path_bytes = path.encode("utf-8")
    except UnicodeEncodeError as error:
        raise ValueError("SD paths must be valid UTF-8") from error
    if not path or len(path_bytes) > MAX_PATH_BYTES:
        raise ValueError(f"SD file paths must contain 1–{MAX_PATH_BYTES} UTF-8 bytes")

    components = path.split("/")
    if any(not component or component in (".", "..") for component in components):
        raise ValueError("SD paths must be relative and cannot contain empty or traversal components")
    for component in components:
        if any(
            ord(character) < 0x20
            or ord(character) == 0x7F
            or character in "\\:"
            for character in component
        ):
            raise ValueError("SD paths cannot contain control characters, backslashes, or colons")

    root_name = components[0]
    if (
        len(root_name.encode("utf-8")) == 12
        and root_name[:4].upper() == "DTAP"
        and all(character in "0123456789abcdefABCDEF" for character in root_name[4:8])
        and root_name[8] == "."
        and root_name[9:].upper() in ("TMP", "BAK")
    ):
        raise ValueError("SD paths cannot use reserved DTAPI transaction filenames")
    return path


def collect_upload_files(source_dir=DEFAULT_SOURCE_DIR, remote_dir=""):
    source_dir = Path(source_dir)
    if source_dir.is_symlink():
        raise ValueError("the source directory must not be a symbolic link")
    source_dir = source_dir.resolve(strict=True)
    if not source_dir.is_dir():
        raise ValueError(f"source path is not a directory: {source_dir}")

    if remote_dir:
        validate_sd_path(remote_dir)

    files = []
    for local_path in sorted(source_dir.rglob("*")):
        if local_path.is_symlink():
            raise ValueError(f"symbolic links are not supported: {local_path}")
        if local_path.is_dir():
            continue
        if not local_path.is_file():
            raise ValueError(f"source contains a non-regular file: {local_path}")

        relative_path = local_path.relative_to(source_dir).as_posix()
        remote_path = f"{remote_dir}/{relative_path}" if remote_dir else relative_path
        validate_sd_path(remote_path)
        size = local_path.stat().st_size
        if size > MAX_FILE_SIZE:
            raise ValueError(f"file exceeds the 8 MiB SD upload limit: {local_path}")
        files.append(UploadFile(local_path, remote_path, size))
    return files


class SDCardUpdater:
    def __init__(self, base_url, timeout=DEFAULT_TIMEOUT):
        parsed_url = urlsplit(base_url)
        if (
            parsed_url.scheme not in ("http", "https")
            or not parsed_url.netloc
            or parsed_url.path not in ("", "/")
            or parsed_url.query
            or parsed_url.fragment
            or parsed_url.username is not None
            or parsed_url.password is not None
        ):
            raise ValueError("base URL must be an HTTP(S) device origin, for example http://dipstick.local")
        if timeout <= 0:
            raise ValueError("request timeout must be positive")
        self.base_url = base_url.rstrip("/")
        self.timeout = timeout

    def _request(self, path, data=None, headers=None):
        request = Request(self.base_url + path, data=data, headers=headers or {})
        for attempt in range(MAX_BUSY_RETRIES + 1):
            try:
                with urlopen(request, timeout=self.timeout) as response:
                    return response.read()
            except HTTPError as error:
                detail = error.read().decode("utf-8", "replace").strip()
                is_retryable_busy = (
                    error.code == 503
                    and path.startswith("/api/v1/sd/")
                    and any(message in detail.lower() for message in RETRYABLE_BUSY_ERRORS)
                )
                if is_retryable_busy and attempt < MAX_BUSY_RETRIES:
                    delay = BUSY_RETRY_DELAY_SECONDS * (2 ** attempt)
                    print(
                        f"NanoVNA is busy; retrying {path} in {delay} seconds "
                        f"({attempt + 1}/{MAX_BUSY_RETRIES})...",
                        file=sys.stderr,
                    )
                    time.sleep(delay)
                    continue

                message = f"HTTP {error.code} for {path}"
                if detail:
                    message += f": {detail}"
                raise SDCardUpdateError(message) from error
            except (URLError, TimeoutError) as error:
                reason = getattr(error, "reason", error)
                raise SDCardUpdateError(f"request failed for {path}: {reason}") from error

    @staticmethod
    def _decode_json(response, operation):
        try:
            value = json.loads(response.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as error:
            raise SDCardUpdateError(f"device returned invalid JSON after {operation}") from error
        if not isinstance(value, dict):
            raise SDCardUpdateError(f"device returned an invalid response after {operation}")
        return value

    def login(self, username, password):
        body = json.dumps({"username": username, "password": password}).encode("utf-8")
        response = self._request(
            "/api/v1/auth/login",
            data=body,
            headers={"Content-Type": "application/json"},
        )
        result = self._decode_json(response, "login")
        token = result.get("token")
        if not isinstance(token, str) or not token:
            raise SDCardUpdateError("login response did not contain a session token")
        return token

    def logout(self, token):
        try:
            self._request(
                "/api/v1/auth/logout",
                data=b"",
                headers={"Authorization": f"Bearer {token}"},
            )
        except (SDCardUpdateError, OSError):
            pass

    def list_directory(self, token, path):
        query = urlencode({"path": path, "offset": 0})
        response = self._request(
            f"/api/v1/sd/files?{query}",
            headers={"Authorization": f"Bearer {token}"},
        )
        result = self._decode_json(response, f"listing of {path or 'SD root'}")
        if result.get("path") != path or not isinstance(result.get("entries"), list):
            raise SDCardUpdateError(f"device returned an invalid directory listing for {path or 'SD root'}")

    def create_directory(self, token, path):
        query = urlencode({"path": path})
        response = self._request(
            f"/api/v1/sd/directory?{query}",
            data=b"",
            headers={"Authorization": f"Bearer {token}"},
        )
        result = self._decode_json(response, f"creation of {path}")
        if result.get("ok") is not True or result.get("path") != path:
            raise SDCardUpdateError(f"device did not confirm creation of SD directory {path}")

    def verify_destination_directories(self, token, files):
        directories = set()
        for item in files:
            directory = PurePosixPath(item.remote_path).parent
            while directory.as_posix() != ".":
                directories.add(directory.as_posix())
                directory = directory.parent
        for directory in sorted(directories, key=lambda value: (value.count("/"), value)):
            try:
                self.list_directory(token, directory)
            except SDCardUpdateError as error:
                if "HTTP 404" in str(error):
                    print(f"Creating missing SD directory: {directory}")
                    self.create_directory(token, directory)
                    self.list_directory(token, directory)
                    continue
                raise

    def upload(self, token, item):
        data = item.local_path.read_bytes()
        if len(data) != item.size:
            raise SDCardUpdateError(f"file changed while preparing upload: {item.local_path}")
        if len(data) > MAX_FILE_SIZE:
            raise SDCardUpdateError(f"file exceeds the 8 MiB SD upload limit: {item.local_path}")

        query = urlencode({"path": item.remote_path, "overwrite": "true"})
        response = self._request(
            f"/api/v1/sd/file?{query}",
            data=data,
            headers={
                "Authorization": f"Bearer {token}",
                "Content-Type": "application/octet-stream",
            },
        )
        result = self._decode_json(response, f"upload of {item.remote_path}")
        if result.get("ok") is not True or result.get("bytes") != len(data):
            raise SDCardUpdateError(f"device did not confirm the complete upload of {item.remote_path}")

    def update_files(self, files, username, password, on_upload=None):
        token = self.login(username, password)
        total_bytes = 0
        try:
            self.verify_destination_directories(token, files)
            for item in files:
                if on_upload is not None:
                    on_upload(item)
                self.upload(token, item)
                total_bytes += item.size
        finally:
            self.logout(token)
        return total_bytes


def parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="Upload local SD card files to a NanoVNA DipStick Companion over its REST API."
    )
    parser.add_argument(
        "--base-url",
        default="http://dipstick.local",
        help="device origin (default: %(default)s)",
    )
    parser.add_argument(
        "--username", default="dipstick", help="WebGUI login name (default: %(default)s)"
    )
    parser.add_argument(
        "--source-dir",
        type=Path,
        default=DEFAULT_SOURCE_DIR,
        help="local directory to upload (default: repository sdcard/)",
    )
    parser.add_argument("--remote-dir", default="", help="relative directory on the card; defaults to its root")
    parser.add_argument(
        "--timeout",
        type=int,
        default=DEFAULT_TIMEOUT,
        help="per-request timeout in seconds (default: %(default)s)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="validate and list files without contacting the device",
    )
    args = parser.parse_args(argv)
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    return args


def get_webgui_password(username):
    return os.environ.get("DIPSTICK_PASSWORD", DEFAULT_WEBGUI_PASSWORD)


def main(argv=None):
    args = parse_args(argv)
    try:
        files = collect_upload_files(args.source_dir, args.remote_dir)
        if not files:
            raise ValueError("source directory contains no files to upload")
        total_bytes = sum(item.size for item in files)
        print(f"Validated {len(files)} files ({total_bytes} bytes).")
        if args.dry_run:
            for item in files:
                print(f"{item.remote_path} ({item.size} bytes)")
            return 0

        updater = SDCardUpdater(args.base_url, args.timeout)
        password = get_webgui_password(args.username)
        uploaded_bytes = updater.update_files(
            files,
            args.username,
            password,
            on_upload=lambda item: print(
                f"Uploading {item.remote_path} ({item.size} bytes)..."
            ),
        )
        print(f"Updated {len(files)} files ({uploaded_bytes} bytes).")
        return 0
    except (OSError, ValueError, SDCardUpdateError) as error:
        print(f"SD card update failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())