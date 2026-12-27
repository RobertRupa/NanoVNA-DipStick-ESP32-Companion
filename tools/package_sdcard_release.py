#!/usr/bin/env python3
"""Create and validate the SD-card asset archive for a release."""

import argparse
import zipfile
from pathlib import Path


def package_sdcard(source_dir, archive_path):
    source_dir = Path(source_dir)
    if source_dir.is_symlink() or not source_dir.is_dir():
        raise ValueError(f"SD-card source is not a directory: {source_dir}")
    source_dir = source_dir.resolve()

    archive_path = Path(archive_path)
    archive_resolved = archive_path.resolve()
    try:
        archive_resolved.relative_to(source_dir)
    except ValueError:
        pass
    else:
        raise ValueError("SD-card archive output must be outside the source directory")

    entries = sorted(source_dir.rglob("*"), key=lambda path: path.relative_to(source_dir).as_posix())
    files = []
    expected_names = []
    for path in entries:
        if path.is_symlink():
            raise ValueError(f"Symlinks are not supported in SD-card assets: {path}")
        relative_path = path.relative_to(source_dir).as_posix()
        if path.is_dir():
            expected_names.append(f"{relative_path}/")
        elif path.is_file():
            expected_names.append(relative_path)
            files.append((path, relative_path))
        else:
            raise ValueError(f"Unsupported SD-card asset: {path}")

    if not files:
        raise ValueError(f"SD-card source contains no files: {source_dir}")

    archive_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path, relative_path in zip(entries, expected_names):
            archive.write(path, relative_path)

    with zipfile.ZipFile(archive_path) as archive:
        if archive.testzip() is not None:
            raise ValueError(f"SD-card ZIP has a corrupt member: {archive.testzip()}")
        if archive.namelist() != expected_names:
            raise ValueError("SD-card ZIP contents do not match the source directory")
        for path, relative_path in files:
            if archive.read(relative_path) != path.read_bytes():
                raise ValueError(f"SD-card ZIP member differs from its source: {relative_path}")

    return len(files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_dir", type=Path, help="directory whose contents are packaged")
    parser.add_argument("archive_path", type=Path, help="output ZIP file")
    args = parser.parse_args()
    try:
        file_count = package_sdcard(args.source_dir, args.archive_path)
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.error(str(error))
    print(f"Validated SD-card archive {args.archive_path} ({file_count} files)")


if __name__ == "__main__":
    main()