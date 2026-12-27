#!/usr/bin/env python3

import argparse
import json
import re
import shutil
import subprocess
import tempfile
from pathlib import Path
from urllib.parse import urlsplit

try:
    from . import package_sd_apps
except ImportError:
    import package_sd_apps


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_APPS_ROOT = REPOSITORY_ROOT / "sdcard/companion/apps"
CATALOG_FORMAT = "dipstick-app-catalog-v1"
CATALOG_FILENAME = "manifest.json"
APP_DEFINITIONS = {
    "wiki": {"name": "Wiki", "packager": "wiki"},
    "electrical-kb": {"name": "Electrical KB", "packager": "electrical-kb"},
    "ham-kb": {"name": "HAM KB", "packager": "ham-kb"},
    "dipdesk": {"name": "DipDesk", "packager": "dipdesk"},
}
REQUIRED_MANIFEST_FIELDS = {
    "format",
    "name",
    "version",
    "gitUrl",
    "thumbnail",
    "description",
    "requiresLogin",
    "entry",
}
MANIFEST_STRING_LIMITS = {
    "name": 80,
    "version": 32,
    "gitUrl": 256,
    "thumbnail": 128,
    "description": 256,
    "entry": 128,
}
REPOSITORY_PART_PATTERN = re.compile(r"[A-Za-z0-9_.-]+\Z")
IGNORED_REPOSITORY_ITEMS = {
    ".editorconfig",
    ".gitattributes",
    ".github",
    ".gitignore",
    ".git",
    "LICENSE",
    "LICENSE.md",
    "LICENSE.txt",
    "README",
    "README.md",
}


class RefreshError(ValueError):
    pass


def _validate_repository_url(git_url):
    if not isinstance(git_url, str) or not git_url.strip():
        raise RefreshError("manifest is missing a valid gitUrl")
    try:
        parsed_url = urlsplit(git_url)
    except ValueError as error:
        raise RefreshError(f"gitUrl must be an HTTPS GitHub URL: {error}") from error
    path_parts = parsed_url.path.strip("/").split("/")
    if (
        parsed_url.scheme != "https"
        or parsed_url.netloc.lower() != "github.com"
        or parsed_url.username is not None
        or parsed_url.password is not None
        or parsed_url.query
        or parsed_url.fragment
        or len(path_parts) != 2
        or any(part in {"", ".", ".."} or not REPOSITORY_PART_PATTERN.fullmatch(part) for part in path_parts)
    ):
        raise RefreshError("gitUrl must be an HTTPS GitHub URL in owner/repository form")
    return git_url.rstrip("/")


def _validate_manifest(app_id, manifest):
    if not isinstance(manifest, dict):
        raise RefreshError(f"manifest for {app_id} must be a JSON object")
    missing_fields = REQUIRED_MANIFEST_FIELDS.difference(manifest)
    if missing_fields:
        raise RefreshError(
            f"manifest for {app_id} is missing required fields: " + ", ".join(sorted(missing_fields))
        )
    if manifest["format"] != "dipstick-app-v1":
        raise RefreshError(f"manifest for {app_id} has an unsupported format")
    if manifest["name"] != APP_DEFINITIONS[app_id]["name"]:
        raise RefreshError(f"manifest name does not match app ID {app_id}")
    for field, max_bytes in MANIFEST_STRING_LIMITS.items():
        value = manifest[field]
        if not isinstance(value, str) or not value.strip():
            raise RefreshError(f"manifest field {field!r} for {app_id} must be a non-empty string")
        if len(value.encode("utf-8")) > max_bytes:
            raise RefreshError(f"manifest field {field!r} for {app_id} exceeds {max_bytes} bytes")
    if not isinstance(manifest["requiresLogin"], bool):
        raise RefreshError(f"manifest field 'requiresLogin' for {app_id} must be a boolean")
    if manifest["entry"] != "index.html" or manifest["thumbnail"] != "thumbnail.svg":
        raise RefreshError(f"manifest for {app_id} must use index.html and thumbnail.svg")
    _validate_repository_url(manifest["gitUrl"])
    return manifest


def _read_manifest(apps_root, app_id):
    app_directory = apps_root / app_id
    manifest_path = app_directory / "manifest.json"
    if app_directory.is_symlink() or (app_directory.exists() and not app_directory.is_dir()):
        raise RefreshError(f"application directory is unsafe: {app_id}")
    if not app_directory.exists():
        return None
    if manifest_path.is_symlink():
        raise RefreshError(f"application manifest is unsafe: {app_id}")
    if not manifest_path.exists():
        return None
    if not manifest_path.is_file():
        raise RefreshError(f"application manifest is unsafe: {app_id}")
    try:
        content = manifest_path.read_bytes()
        if len(content) > 4096:
            raise RefreshError(f"manifest for {app_id} exceeds 4 KiB")
        manifest = json.loads(content.decode("utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RefreshError(f"unable to read manifest for {app_id}: {error}") from error
    return _validate_manifest(app_id, manifest)


def _read_catalog(apps_root):
    manifest_path = apps_root / CATALOG_FILENAME
    if manifest_path.is_symlink() or not manifest_path.is_file():
        raise RefreshError(f"application catalog is missing or unsafe: {manifest_path}")
    try:
        content = manifest_path.read_bytes()
        if len(content) > 4096:
            raise RefreshError("application catalog exceeds 4 KiB")
        catalog = json.loads(content.decode("utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise RefreshError(f"unable to read application catalog: {error}") from error
    if not isinstance(catalog, dict) or catalog.get("format") != CATALOG_FORMAT:
        raise RefreshError(f"application catalog must use {CATALOG_FORMAT}")
    entries = catalog.get("apps")
    if not isinstance(entries, list) or not entries:
        raise RefreshError("application catalog must contain a non-empty apps list")

    result = {}
    for entry in entries:
        if not isinstance(entry, dict) or set(entry) != {"id", "gitUrl"}:
            raise RefreshError("each application catalog entry must contain only id and gitUrl")
        app_id = entry["id"]
        if not isinstance(app_id, str) or app_id not in APP_DEFINITIONS:
            raise RefreshError(f"unknown application ID in catalog: {app_id!r}")
        if app_id in result:
            raise RefreshError(f"duplicate application ID in catalog: {app_id}")
        result[app_id] = _validate_repository_url(entry["gitUrl"])
    return result


def _clone_repository(git_url, destination):
    try:
        subprocess.run(
            ["git", "clone", "--quiet", "--depth", "1", "--", git_url, str(destination)],
            check=True,
            capture_output=True,
            text=True,
            timeout=300,
        )
    except (OSError, subprocess.SubprocessError) as error:
        details = getattr(error, "stderr", None)
        if isinstance(details, bytes):
            details = details.decode("utf-8", errors="replace")
        details = details.strip() if isinstance(details, str) else ""
        raise RefreshError(f"unable to clone {git_url}: {details or error}") from error
    if not destination.is_dir():
        raise RefreshError(f"git clone did not produce a source directory for {git_url}")


def _copy_repository_sources(repository_root, source_root):
    source_root.mkdir(parents=True)
    for item in sorted(repository_root.iterdir()):
        if item.name in IGNORED_REPOSITORY_ITEMS:
            continue
        if item.is_symlink():
            raise RefreshError(f"application source repositories must not contain symbolic links: {item.name}")
        destination = source_root / item.name
        if item.is_dir():
            for descendant in item.rglob("*"):
                if descendant.is_symlink():
                    relative_path = descendant.relative_to(repository_root).as_posix()
                    raise RefreshError(f"application source repositories must not contain symbolic links: {relative_path}")
            shutil.copytree(item, destination)
        elif item.is_file():
            shutil.copyfile(item, destination)


def _package_app(app_id, source_root, output_directory, existing_app_directory, manifest):
    output_directory.mkdir(parents=True)
    readme = existing_app_directory / "README.md"
    if readme.is_file() and not readme.is_symlink():
        shutil.copyfile(readme, output_directory / "README.md")

    packager = APP_DEFINITIONS[app_id]["packager"]
    if packager == "wiki":
        packaged_manifest = package_sd_apps.package_wiki(source_root, output_directory, manifest)
    elif packager == "electrical-kb":
        packaged_manifest = package_sd_apps.package_electrical_kb(source_root, output_directory, manifest)
    elif packager == "ham-kb":
        packaged_manifest = package_sd_apps.package_ham_kb(source_root, output_directory, manifest)
    else:
        packaged_manifest = package_sd_apps.package_dipdesk(source_root / "index.html", output_directory, manifest)

    written_manifest = json.loads((output_directory / "manifest.json").read_text(encoding="utf-8"))
    if written_manifest != packaged_manifest or written_manifest["gitUrl"] != manifest["gitUrl"]:
        raise RefreshError(f"packaged manifest metadata changed unexpectedly for {app_id}")
    _validate_manifest(app_id, written_manifest)


def _remove_package(path):
    if path.is_symlink():
        path.unlink()
    elif path.is_dir():
        shutil.rmtree(path)
    elif path.exists():
        path.unlink()


def _install_packages(apps_root, staged_root, backup_root, app_ids):
    for app_id in app_ids:
        destination = apps_root / app_id
        staged = staged_root / app_id
        if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
            raise RefreshError(f"application output is not a safe directory: {app_id}")
        if staged.is_symlink() or not staged.is_dir():
            raise RefreshError(f"staged application package is missing or unsafe: {app_id}")

    installed = []
    backups = {}
    try:
        for app_id in app_ids:
            destination = apps_root / app_id
            staged = staged_root / app_id
            backup = backup_root / app_id
            if destination.exists():
                backup_root.mkdir(parents=True, exist_ok=True)
                destination.replace(backup)
                backups[app_id] = backup
            try:
                staged.replace(destination)
            except OSError:
                if app_id in backups:
                    backups[app_id].replace(destination)
                    del backups[app_id]
                raise
            installed.append(app_id)
    except OSError as error:
        rollback_errors = []
        for app_id in reversed(installed):
            destination = apps_root / app_id
            try:
                _remove_package(destination)
                if app_id in backups:
                    backups[app_id].replace(destination)
            except OSError as rollback_error:
                rollback_errors.append(f"{app_id}: {rollback_error}")
        details = f"; rollback failed for {', '.join(rollback_errors)}" if rollback_errors else ""
        raise RefreshError(f"unable to install refreshed applications: {error}{details}") from error


def refresh_sd_apps(apps_root=DEFAULT_APPS_ROOT, app_ids=None):
    apps_root = Path(apps_root)
    if apps_root.is_symlink() or not apps_root.is_dir():
        raise RefreshError(f"application package directory is missing or unsafe: {apps_root}")
    apps_root = apps_root.resolve()
    catalog = _read_catalog(apps_root)
    selected_app_ids = list(catalog) if app_ids is None else list(app_ids)
    if not selected_app_ids or len(selected_app_ids) != len(set(selected_app_ids)):
        raise RefreshError("select one or more distinct application IDs")
    unknown_ids = set(selected_app_ids).difference(APP_DEFINITIONS)
    if unknown_ids:
        raise RefreshError("unknown application IDs: " + ", ".join(sorted(unknown_ids)))
    unlisted_ids = set(selected_app_ids).difference(catalog)
    if unlisted_ids:
        raise RefreshError("application IDs are not listed in the catalog: " + ", ".join(sorted(unlisted_ids)))

    manifests = {}
    for app_id in selected_app_ids:
        manifest = _read_manifest(apps_root, app_id)
        if manifest is None:
            manifest = {"gitUrl": catalog[app_id]}
        else:
            manifest["gitUrl"] = catalog[app_id]
        manifests[app_id] = manifest
    with tempfile.TemporaryDirectory(prefix=".refresh-sd-apps-", dir=apps_root.parent) as temp:
        work_root = Path(temp)
        repository_root = work_root / "repositories"
        source_root = work_root / "sources"
        staged_root = work_root / "packages"
        backup_root = work_root / "backups"
        for directory in (repository_root, source_root, staged_root):
            directory.mkdir()

        for app_id, manifest in manifests.items():
            repository_path = repository_root / app_id
            app_source_path = source_root / app_id
            staged_app_path = staged_root / app_id
            try:
                _clone_repository(manifest["gitUrl"], repository_path)
                _copy_repository_sources(repository_path, app_source_path)
                _package_app(app_id, app_source_path, staged_app_path, apps_root / app_id, manifest)
            except RefreshError as error:
                raise RefreshError(f"{APP_DEFINITIONS[app_id]['name']} refresh failed: {error}") from error
            except (OSError, UnicodeError, ValueError) as error:
                raise RefreshError(f"{APP_DEFINITIONS[app_id]['name']} source validation failed: {error}") from error

        _install_packages(apps_root, staged_root, backup_root, selected_app_ids)
    return selected_app_ids


def main(argv=None):
    parser = argparse.ArgumentParser(description="Refresh SD app packages listed in the central catalog manifest.")
    parser.add_argument("--apps-root", type=Path, default=DEFAULT_APPS_ROOT)
    parser.add_argument("--app", action="append", choices=tuple(APP_DEFINITIONS), help="refresh one app (repeatable)")
    args = parser.parse_args(argv)
    try:
        refreshed = refresh_sd_apps(args.apps_root, args.app)
    except RefreshError as error:
        parser.exit(1, f"Refresh failed: {error}\n")
    print("Refreshed SD apps: " + ", ".join(refreshed))


if __name__ == "__main__":
    main()