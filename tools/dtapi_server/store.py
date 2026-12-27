"""Filesystem-backed SD card store with DTAPI path and transfer limits."""

from dataclasses import dataclass
import os
from pathlib import Path
import secrets
import stat

from .protocol import validate_path


MAX_FILE_SIZE = 8 * 1024 * 1024
MAX_LIST_NAME_BYTES = 123
MAX_U32 = 0xFFFFFFFF


class PathViolationError(ValueError):
    """A path is invalid or resolves outside the configured card root."""


@dataclass(frozen=True)
class FileEntry:
    name: str
    size: int
    is_directory: bool


class UploadTransaction:
    def __init__(self, temporary_path: Path, destination: Path, size: int,
                 overwrite: bool):
        self.temporary_path = temporary_path
        self.destination = destination
        self.size = size
        self.overwrite = overwrite
        self.written = 0
        self.file = temporary_path.open("wb")
        self.closed = False

    def write(self, data: bytes, offset: int) -> None:
        if self.closed or offset != self.written or not data:
            raise ValueError("upload sequence or offset is invalid")
        if len(data) > self.size - self.written:
            raise ValueError("upload exceeds declared file size")
        self.file.write(data)
        self.written += len(data)

    def finish(self) -> None:
        if self.closed or self.written != self.size:
            raise ValueError("upload does not match declared file size")
        self.file.flush()
        os.fsync(self.file.fileno())
        self.file.close()
        self.closed = True
        try:
            if self.overwrite:
                os.replace(self.temporary_path, self.destination)
            else:
                os.link(self.temporary_path, self.destination)
                self.temporary_path.unlink()
        except Exception:
            self.abort()
            raise

    def abort(self) -> None:
        if not self.closed:
            self.file.close()
            self.closed = True
        try:
            self.temporary_path.unlink()
        except FileNotFoundError:
            pass


class FileStore:
    def __init__(self, root: Path | str):
        self.root = Path(root).resolve(strict=True)
        if not self.root.is_dir():
            raise NotADirectoryError(f"SD card root is not a directory: {self.root}")

    @classmethod
    def default_root(cls) -> Path:
        return Path(__file__).resolve().parents[2] / "sdcard"

    def _resolve(self, path: str, allow_root: bool = False,
                 strict: bool = True) -> Path:
        try:
            valid_path = validate_path(path, allow_root=allow_root)
            candidate = self.root.joinpath(*valid_path.split("/")) if valid_path else self.root
            resolved = candidate.resolve(strict=strict)
            resolved.relative_to(self.root)
            return resolved
        except FileNotFoundError:
            raise
        except (ValueError, OSError, RuntimeError) as error:
            if isinstance(error, PathViolationError):
                raise
            raise PathViolationError(str(error)) from error

    def list_directory(self, path: str = "") -> list[FileEntry]:
        directory = self._resolve(path, allow_root=True)
        if not directory.is_dir():
            raise NotADirectoryError(path)
        entries = []
        with os.scandir(directory) as children:
            for child in children:
                try:
                    name_bytes = child.name.encode("utf-8")
                    if len(name_bytes) > MAX_LIST_NAME_BYTES:
                        continue
                    relative_path = f"{path}/{child.name}" if path else child.name
                    validate_path(relative_path)
                    entry_path = self._resolve(relative_path)
                    info = entry_path.stat()
                except (OSError, ValueError, UnicodeEncodeError):
                    continue
                is_directory = stat.S_ISDIR(info.st_mode)
                size = 0 if is_directory else info.st_size
                if size > MAX_U32:
                    continue
                entries.append(FileEntry(child.name, size, is_directory))
        return sorted(entries, key=lambda entry: entry.name)

    def create_directory(self, path: str) -> bool:
        directory = self._resolve(path, strict=False)
        parent = directory.parent
        if not parent.is_dir():
            if parent.exists():
                raise NotADirectoryError(str(parent))
            raise FileNotFoundError(str(parent))
        try:
            directory.mkdir()
        except FileExistsError:
            if directory.is_dir():
                return False
            raise
        return True

    def stat_path(self, path: str) -> FileEntry:
        resolved = self._resolve(path)
        info = resolved.stat()
        is_directory = stat.S_ISDIR(info.st_mode)
        size = 0 if is_directory else info.st_size
        if size > MAX_U32:
            raise ValueError("file exceeds the DTAPI size field")
        return FileEntry(Path(path).name, size, is_directory)

    def read_file(self, path: str) -> bytes:
        resolved = self._resolve(path)
        if not resolved.is_file():
            raise IsADirectoryError(path)
        size = resolved.stat().st_size
        if size > MAX_FILE_SIZE:
            raise ValueError("file exceeds the 8 MiB transfer limit")
        return resolved.read_bytes()

    def begin_upload(self, path: str, size: int,
                     overwrite: bool = False) -> UploadTransaction:
        if not 0 <= size <= MAX_FILE_SIZE:
            raise ValueError("file exceeds the 8 MiB transfer limit")
        destination = self._resolve(path, strict=False)
        parent = destination.parent
        if not parent.is_dir():
            raise FileNotFoundError(str(parent))
        try:
            info = destination.stat()
        except FileNotFoundError:
            info = None
        if info is not None and stat.S_ISDIR(info.st_mode):
            raise IsADirectoryError(path)
        if info is not None and not overwrite:
            raise FileExistsError(path)

        for _ in range(32):
            temporary = parent / f"DTAP{secrets.token_hex(2).upper()}.TMP"
            try:
                descriptor = os.open(
                    temporary,
                    os.O_WRONLY | os.O_CREAT | os.O_EXCL,
                    0o600,
                )
            except FileExistsError:
                continue
            os.close(descriptor)
            return UploadTransaction(temporary, destination, size, overwrite)
        raise OSError("could not allocate a DTAPI upload temporary file")

    def write_file(self, path: str, data: bytes, overwrite: bool = False) -> None:
        upload = self.begin_upload(path, len(data), overwrite)
        try:
            if data:
                upload.write(data, 0)
            upload.finish()
        except Exception:
            upload.abort()
            raise

    def delete_file(self, path: str) -> None:
        resolved = self._resolve(path)
        if resolved.is_dir():
            raise IsADirectoryError(path)
        resolved.unlink()