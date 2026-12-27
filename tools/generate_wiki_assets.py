#!/usr/bin/env python3

import argparse
import hashlib
import json
import re
import shutil
import sys
from dataclasses import dataclass
from pathlib import Path, PurePosixPath


MIME_TYPES = {
    ".html": "text/html",
    ".css": "text/css",
    ".js": "application/javascript",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".jpg": "image/jpeg",
    ".jpeg": "image/jpeg",
    ".json": "application/json",
}
IMAGE_MIME_TYPES = {"image/svg+xml", "image/png", "image/jpeg"}
REQUIRED_ASSETS = {
    "index.html",
    "assets/css/style.css",
    "assets/js/wiki.js",
    "theme/layout.html",
    "theme/default.css",
    "topics/catalog.json",
}
SECTION_PATH_RE = re.compile(r"topics/[a-z0-9-]+/sections/[a-z0-9-]+\.html\Z")
IDENTIFIER_RE = re.compile(r"[a-z0-9-]+\Z")


@dataclass(frozen=True)
class WikiAsset:
    relative_path: str
    uri: str
    mime_type: str
    symbol: str
    embed_name: str


def _is_relative_to(path, parent):
    try:
        path.relative_to(parent)
        return True
    except ValueError:
        return False


def _asset_for_path(source_root, source_path):
    relative_path = source_path.relative_to(source_root).as_posix()
    extension = source_path.suffix.lower()
    if extension not in MIME_TYPES:
        return None

    digest = hashlib.sha256(relative_path.encode("utf-8")).hexdigest()[:12]
    slug = re.sub(r"[^A-Za-z0-9_]+", "_", relative_path).strip("_")
    embed_name = f"wiki_asset_{digest}_{slug}"
    if extension:
        embed_name += extension
    symbol = "_binary_" + embed_name.replace(".", "_")
    uri = "/wiki" if relative_path == "index.html" else f"/wiki/{relative_path}"
    return WikiAsset(relative_path, uri, MIME_TYPES[extension], symbol, embed_name)


def collect_assets(source_root):
    source_root = Path(source_root).resolve()
    if not source_root.is_dir():
        raise ValueError(f"wiki source root is not a directory: {source_root}")

    assets = []
    for source_path in sorted(source_root.rglob("*")):
        if source_path.is_symlink():
            resolved_path = source_path.resolve()
            if not _is_relative_to(resolved_path, source_root):
                raise ValueError(f"asset path resolves outside the wiki source root: {source_path}")
        if not source_path.is_file():
            continue

        asset = _asset_for_path(source_root, source_path)
        if asset is not None:
            assets.append(asset)

    uris = [asset.uri for asset in assets]
    symbols = [asset.symbol for asset in assets]
    if len(uris) != len(set(uris)):
        raise ValueError("wiki assets contain duplicate URIs")
    if len(symbols) != len(set(symbols)):
        raise ValueError("wiki assets contain duplicate linker symbols")
    return assets


def _read_catalog(source_root):
    catalog_path = source_root / "topics/catalog.json"
    try:
        catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"unable to read wiki topic catalog: {error}") from error
    if not isinstance(catalog, dict) or not isinstance(catalog.get("topics"), list) or not catalog["topics"]:
        raise ValueError("wiki topic catalog must contain a non-empty topics list")
    return catalog


def validate_catalog(source_root, assets):
    source_root = Path(source_root).resolve()
    by_path = {asset.relative_path: asset for asset in assets}
    missing_assets = REQUIRED_ASSETS.difference(by_path)
    if missing_assets:
        raise ValueError("required wiki assets are missing: " + ", ".join(sorted(missing_assets)))

    catalog = _read_catalog(source_root)
    topic_ids = set()
    section_ids = set()
    section_paths = set()
    for topic in catalog["topics"]:
        if not isinstance(topic, dict):
            raise ValueError("wiki catalog contains an invalid topic")
        topic_id = topic.get("id")
        if not isinstance(topic_id, str) or not IDENTIFIER_RE.fullmatch(topic_id) or topic_id in topic_ids:
            raise ValueError("wiki catalog contains an invalid or duplicate topic ID")
        topic_ids.add(topic_id)
        if not isinstance(topic.get("title"), str) or not topic["title"].strip():
            raise ValueError(f"wiki topic {topic_id!r} has no title")
        sections = topic.get("sections")
        if not isinstance(sections, list) or not sections:
            raise ValueError(f"wiki topic {topic_id!r} must contain sections")

        for section in sections:
            if not isinstance(section, dict):
                raise ValueError(f"wiki topic {topic_id!r} contains an invalid section")
            section_id = section.get("id")
            if not isinstance(section_id, str) or not IDENTIFIER_RE.fullmatch(section_id) or section_id in section_ids:
                raise ValueError("wiki catalog contains an invalid or duplicate section ID")
            section_ids.add(section_id)
            if not isinstance(section.get("title"), str) or not section["title"].strip():
                raise ValueError(f"wiki section {section_id!r} has no title")

            section_path = section.get("path")
            if not isinstance(section_path, str) or "\\" in section_path:
                raise ValueError(f"wiki section {section_id!r} has an invalid path")
            parsed_path = PurePosixPath(section_path)
            if parsed_path.is_absolute() or ".." in parsed_path.parts or not SECTION_PATH_RE.fullmatch(section_path):
                raise ValueError(f"wiki section {section_id!r} path is outside the allowed topic sections")
            if section_path not in by_path:
                raise ValueError(f"wiki section {section_id!r} references a missing fragment: {section_path}")
            if section_path in section_paths:
                raise ValueError(f"wiki fragment is listed more than once in the catalog: {section_path}")
            section_paths.add(section_path)

            fragment_path = source_root / section_path
            try:
                fragment_path.resolve().relative_to(source_root)
            except ValueError as error:
                raise ValueError(f"wiki section path resolves outside the wiki source root: {section_path}") from error
            content = fragment_path.read_text(encoding="utf-8")
            if re.search(r"<\s*(script|svg|iframe|object|embed|html|head|body)\b", content, re.IGNORECASE):
                raise ValueError(f"wiki fragment {section_path} contains scripts or a nested document")
            if re.search(r"<\s*link\b|\son[a-z]+\s*=", content, re.IGNORECASE):
                raise ValueError(f"wiki fragment {section_path} contains an external resource or inline handler")
            for source in re.findall(r"\bsrc\s*=\s*['\"]([^'\"]+)['\"]", content, re.IGNORECASE):
                if not source.startswith("/wiki/assets/"):
                    raise ValueError(f"wiki fragment {section_path} references an external resource: {source}")
                asset_path = source[len("/wiki/"):]
                referenced_asset = by_path.get(asset_path)
                if referenced_asset is None or referenced_asset.mime_type not in IMAGE_MIME_TYPES:
                    raise ValueError(f"wiki fragment {section_path} references a missing local asset: {source}")

    article_paths = {
        asset.relative_path
        for asset in assets
        if asset.relative_path.startswith("topics/") and "/sections/" in asset.relative_path
        and asset.relative_path.endswith(".html")
    }
    unlisted_articles = article_paths.difference(section_paths)
    if unlisted_articles:
        raise ValueError("wiki articles are not listed in the catalog: " + ", ".join(sorted(unlisted_articles)))
    return catalog


def _c_string(value):
    return json.dumps(value, ensure_ascii=True)


def _cmake_string(value):
    return '"' + str(value).replace("\\", "\\\\").replace('"', '\\"').replace(";", "\\;") + '"'


def _write_generated_c(output_path, assets):
    lines = [
        '#include "wiki_server.h"',
        "",
    ]
    for asset in assets:
        lines.append(f"extern const unsigned char {asset.symbol}_start[];")
        lines.append(f"extern const unsigned char {asset.symbol}_end[];")
    lines.extend(("", "const wiki_embedded_asset_t wiki_assets[] = {"))
    for asset in assets:
        lines.append(
            "  {"
            f"{_c_string(asset.uri)}, {_c_string(asset.mime_type)}, "
            f"{asset.symbol}_start, {asset.symbol}_end"
            "},"
        )
    lines.extend(
        (
            "};",
            "",
            "const size_t wiki_asset_count = sizeof(wiki_assets) / sizeof(wiki_assets[0]);",
            "",
        )
    )
    output_path.write_text("\n".join(lines), encoding="utf-8")


def _write_generated_cmake(output_path, output_dir, assets):
    embedded_paths = [output_dir / "embedded" / asset.embed_name for asset in assets]
    lines = [f"set(WIKI_ASSET_SOURCE {_cmake_string(output_dir / 'wiki_assets.c')})", "set(WIKI_ASSET_EMBED_FILES"]
    lines.extend(f"  {_cmake_string(path)}" for path in embedded_paths)
    lines.extend((")", ""))
    output_path.write_text("\n".join(lines), encoding="utf-8")


def generate(source_root, output_dir):
    source_root = Path(source_root).resolve()
    output_dir = Path(output_dir).resolve()
    if _is_relative_to(output_dir, source_root):
        raise ValueError("generated wiki assets directory must be outside the wiki source root")

    assets = collect_assets(source_root)
    validate_catalog(source_root, assets)

    embedded_dir = output_dir / "embedded"
    embedded_dir.mkdir(parents=True, exist_ok=True)
    for asset in assets:
        shutil.copyfile(source_root / asset.relative_path, embedded_dir / asset.embed_name)

    _write_generated_c(output_dir / "wiki_assets.c", assets)
    _write_generated_cmake(output_dir / "wiki_assets.cmake", output_dir, assets)
    return assets


def main(argv=None):
    parser = argparse.ArgumentParser(description="Validate and stage embedded offline wiki assets.")
    parser.add_argument("--source-root", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    arguments = parser.parse_args(argv)
    try:
        assets = generate(arguments.source_root, arguments.output_dir)
    except (OSError, ValueError) as error:
        print(f"wiki asset generation failed: {error}", file=sys.stderr)
        return 1
    print(f"Generated {len(assets)} wiki asset entries in {arguments.output_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())