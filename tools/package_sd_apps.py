#!/usr/bin/env python3

import argparse
import json
import re
import shutil
import tempfile
from pathlib import Path, PurePosixPath

try:
    from . import generate_wiki_assets
except ImportError:
    import generate_wiki_assets


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
WIKI_GIT_URL = "https://github.com/RobertRupa/NanoVNA-DipStick-Wiki"
DIPDESK_GIT_URL = "https://github.com/RobertRupa/NanoVNA-DipStick-SD-DipDesk"
ELECTRICAL_KB_GIT_URL = "https://github.com/RobertRupa/NanoVNA-DipStick-Electrical-KB"
HAM_KB_GIT_URL = "https://github.com/RobertRupa/NanoVNA-DipStick-HAM-KB"
DEFAULT_WIKI_SOURCE = REPOSITORY_ROOT / "docs/wiki"
DEFAULT_WIKI_OUTPUT = REPOSITORY_ROOT / "sdcard/companion/apps/wiki"
DEFAULT_DIPDESK_SOURCE = REPOSITORY_ROOT / "main/dipdesk.html"
DEFAULT_DIPDESK_OUTPUT = REPOSITORY_ROOT / "sdcard/companion/apps/dipdesk"
DEFAULT_ELECTRICAL_KB_SOURCE = REPOSITORY_ROOT / "docs/electrical-kb"
DEFAULT_ELECTRICAL_KB_OUTPUT = REPOSITORY_ROOT / "sdcard/companion/apps/electrical-kb"
DEFAULT_HAM_KB_SOURCE = REPOSITORY_ROOT / "docs/ham-kb"
DEFAULT_HAM_KB_OUTPUT = REPOSITORY_ROOT / "sdcard/companion/apps/ham-kb"
WIKI_ENTRY_SCRIPT = "assets/js/wiki.js"
WIKI_ROOT_PATTERN = re.compile(r'const WIKI_ROOT = "/wiki/";')
ELECTRICAL_KB_SECTION_PATH = re.compile(r"topics/[a-z0-9-]+/sections/[a-z0-9-]+\.html\Z")
HAM_KB_REGION_ID = re.compile(r"[a-z0-9-]{1,24}\Z")
HAM_KB_SECTION_PATH = re.compile(
    r"regions/([a-z0-9-]{1,24})/topics/[a-z0-9-]+/sections/[a-z0-9-]+\.html\Z"
)
ELECTRICAL_KB_REQUIRED_ASSETS = {
    "index.html",
    "theme/layout.html",
    "assets/css/style.css",
    "assets/js/kb.js",
    "assets/js/electrical-tools.js",
    "topics/catalog.json",
}
HAM_KB_REQUIRED_ASSETS = {
    "index.html",
    "theme/layout.html",
    "assets/css/style.css",
    "assets/js/ham-kb.js",
    "regions/index.json",
}
SUPPORTED_APP_ASSET_EXTENSIONS = {".html", ".htm", ".css", ".js", ".mjs", ".json", ".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp", ".ico"}
THUMBNAIL = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 360" role="img" aria-labelledby="title description">
  <title id="title">Wiki</title>
  <desc id="description">Offline RF and NanoVNA field guide</desc>
  <rect width="640" height="360" rx="28" fill="#142330"/>
  <path d="M320 66v112m-95 119 95-119 95 119M164 243l61 54m251-54-61 54" fill="none" stroke="#72d7c5" stroke-linecap="round" stroke-linejoin="round" stroke-width="18"/>
  <circle cx="320" cy="178" r="18" fill="#f2bd61"/>
  <text x="320" y="337" fill="#f5f7f8" font-family="sans-serif" font-size="36" font-weight="700" text-anchor="middle">Wiki</text>
</svg>
"""
DIPDESK_THUMBNAIL = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 360" role="img" aria-labelledby="title description">
  <title id="title">DipDesk</title>
  <desc id="description">NanoVNA-H4 measurement workbench</desc>
  <rect width="640" height="360" rx="28" fill="#142330"/>
  <path d="M72 250h496M92 220l94-78 78 46 94-100 88 71 102-89" fill="none" stroke="#72d7c5" stroke-linecap="round" stroke-linejoin="round" stroke-width="18"/>
  <circle cx="264" cy="188" r="13" fill="#f2bd61"/>
  <text x="320" y="320" fill="#f5f7f8" font-family="sans-serif" font-size="52" font-weight="700" text-anchor="middle">DIPDESK</text>
</svg>
"""
ELECTRICAL_KB_THUMBNAIL = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 360" role="img" aria-labelledby="title description">
  <title id="title">Electrical KB</title>
  <desc id="description">Offline electronics reference with circuit, component, and measurement guides</desc>
  <rect width="640" height="360" rx="28" fill="#142330"/>
  <path d="M94 150h105l20-35 35 70 35-70 35 70 35-35h190M94 150v100h452V150" fill="none" stroke="#72d7c5" stroke-linecap="round" stroke-linejoin="round" stroke-width="15"/>
  <circle cx="94" cy="150" r="18" fill="#f2bd61"/>
  <text x="320" y="320" fill="#f5f7f8" font-family="sans-serif" font-size="42" font-weight="700" text-anchor="middle">ELECTRICAL KB</text>
</svg>
"""
HAM_KB_THUMBNAIL = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 360" role="img" aria-labelledby="title description">
  <title id="title">HAM KB</title>
  <desc id="description">Offline amateur radio knowledge base</desc>
  <rect width="640" height="360" rx="28" fill="#142330"/>
  <path d="M320 84v116m-94 116 94-116 94 116M145 260l81 56m269-56-81 56" fill="none" stroke="#72d7c5" stroke-linecap="round" stroke-linejoin="round" stroke-width="18"/>
  <circle cx="320" cy="200" r="18" fill="#f2bd61"/>
  <text x="320" y="340" fill="#f5f7f8" font-family="sans-serif" font-size="42" font-weight="700" text-anchor="middle">HAM KB</text>
</svg>
"""


def _validate_output_location(source_root, output_directory):
    source_root = source_root.resolve()
    output_directory = Path(output_directory).absolute()
    if output_directory.is_symlink():
        raise ValueError("application output must not be a symbolic link")
    output_directory = output_directory.parent.resolve() / output_directory.name
    try:
        output_directory.relative_to(source_root)
    except ValueError:
        pass
    else:
        raise ValueError("application output must be outside the source root")
    try:
        source_root.relative_to(output_directory)
    except ValueError:
        pass
    else:
        raise ValueError("application output must not contain the source root")
    return source_root, output_directory


def _rewrite_asset(source_path, relative_path, content):
    if relative_path == WIKI_ENTRY_SCRIPT:
        rewritten, replacements = WIKI_ROOT_PATTERN.subn(
            'const WIKI_ROOT = new URL("../../", document.currentScript.src).href;',
            content,
        )
        if replacements != 1:
            raise ValueError("wiki script does not contain its expected embedded-site root")
        return rewritten
    if source_path.suffix.lower() in {".html", ".css", ".js", ".json", ".svg"}:
        return content.replace("/wiki/", "")
    return content


def _preserve_app_readme(output_directory, staged_directory):
    readme = output_directory / "README.md"
    if readme.is_file() and not readme.is_symlink():
        shutil.copyfile(readme, staged_directory / "README.md")


def _with_manifest_metadata(default_manifest, manifest_metadata):
    manifest = dict(default_manifest)
    if manifest_metadata is not None:
        manifest.update(manifest_metadata)
    return manifest


def _collect_electrical_kb_assets(source_root):
    source_root = Path(source_root).resolve()
    if not source_root.is_dir():
        raise ValueError(f"Electrical KB source root is not a directory: {source_root}")

    assets = []
    for source_path in sorted(source_root.rglob("*")):
        if source_path.is_symlink():
            raise ValueError(f"Electrical KB source must not contain symbolic links: {source_path}")
        if not source_path.is_file():
            continue
        relative_path = source_path.relative_to(source_root).as_posix()
        parsed_path = PurePosixPath(relative_path)
        if parsed_path.is_absolute() or any(part in {".", ".."} for part in parsed_path.parts):
            raise ValueError(f"Electrical KB asset path is not relative: {relative_path}")
        if source_path.suffix.lower() not in SUPPORTED_APP_ASSET_EXTENSIONS:
            raise ValueError(f"Electrical KB asset type is not supported: {relative_path}")
        card_path = PurePosixPath("companion/apps/electrical-kb") / parsed_path
        if len(card_path.as_posix().encode("utf-8")) > 126:
            raise ValueError(f"Electrical KB asset path exceeds the DTAPI limit: {relative_path}")
        assets.append(relative_path)

    missing_assets = ELECTRICAL_KB_REQUIRED_ASSETS.difference(assets)
    if missing_assets:
        raise ValueError("required Electrical KB assets are missing: " + ", ".join(sorted(missing_assets)))
    return source_root, assets


def _validate_electrical_kb_catalog(source_root, assets):
    try:
        catalog = json.loads((source_root / "topics/catalog.json").read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"unable to read Electrical KB topic catalog: {error}") from error
    if not isinstance(catalog, dict) or not isinstance(catalog.get("topics"), list) or not catalog["topics"]:
        raise ValueError("Electrical KB topic catalog must contain a non-empty topics list")

    topic_ids = set()
    section_ids = set()
    section_paths = set()
    asset_paths = set(assets)
    for topic in catalog["topics"]:
        if not isinstance(topic, dict):
            raise ValueError("Electrical KB catalog contains an invalid topic")
        topic_id = topic.get("id")
        title = topic.get("title")
        sections = topic.get("sections")
        if not isinstance(topic_id, str) or not re.fullmatch(r"[a-z0-9-]+", topic_id) or topic_id in topic_ids:
            raise ValueError("Electrical KB catalog contains an invalid or duplicate topic ID")
        if not isinstance(title, str) or not title.strip() or not isinstance(sections, list) or not sections:
            raise ValueError(f"Electrical KB topic {topic_id!r} must have a title and sections")
        topic_ids.add(topic_id)
        for section in sections:
            if not isinstance(section, dict):
                raise ValueError(f"Electrical KB topic {topic_id!r} contains an invalid section")
            section_id = section.get("id")
            section_title = section.get("title")
            section_path = section.get("path")
            if not isinstance(section_id, str) or not re.fullmatch(r"[a-z0-9-]+", section_id) or section_id in section_ids:
                raise ValueError("Electrical KB catalog contains an invalid or duplicate section ID")
            if not isinstance(section_title, str) or not section_title.strip():
                raise ValueError(f"Electrical KB section {section_id!r} has no title")
            if not isinstance(section_path, str) or not ELECTRICAL_KB_SECTION_PATH.fullmatch(section_path):
                raise ValueError(f"Electrical KB section {section_id!r} has an invalid path")
            if section_path not in asset_paths:
                raise ValueError(f"Electrical KB section {section_id!r} references a missing fragment: {section_path}")
            if section_path in section_paths:
                raise ValueError(f"Electrical KB fragment is listed more than once: {section_path}")
            section_ids.add(section_id)
            section_paths.add(section_path)

    article_paths = {
        path for path in assets
        if path.startswith("topics/") and "/sections/" in path and path.endswith(".html")
    }
    unlisted_articles = article_paths.difference(section_paths)
    if unlisted_articles:
        raise ValueError("Electrical KB articles are not listed in the catalog: " + ", ".join(sorted(unlisted_articles)))
    return catalog


def _collect_ham_kb_assets(source_root):
    source_root = Path(source_root).resolve()
    if not source_root.is_dir():
        raise ValueError(f"HAM KB source root is not a directory: {source_root}")

    assets = []
    for source_path in sorted(source_root.rglob("*")):
        if source_path.is_symlink():
            raise ValueError(f"HAM KB source must not contain symbolic links: {source_path}")
        if not source_path.is_file():
            continue
        relative_path = source_path.relative_to(source_root).as_posix()
        parsed_path = PurePosixPath(relative_path)
        if parsed_path.is_absolute() or any(part in {"", ".", ".."} for part in parsed_path.parts):
            raise ValueError(f"HAM KB asset path is not relative: {relative_path}")
        if source_path.suffix.lower() not in SUPPORTED_APP_ASSET_EXTENSIONS:
            raise ValueError(f"HAM KB asset type is not supported: {relative_path}")
        card_path = PurePosixPath("companion/apps/ham-kb") / parsed_path
        if len(card_path.as_posix().encode("utf-8")) > 126:
            raise ValueError(f"HAM KB asset path exceeds the DTAPI limit: {relative_path}")
        assets.append(relative_path)

    missing_assets = HAM_KB_REQUIRED_ASSETS.difference(assets)
    if missing_assets:
        raise ValueError("required HAM KB assets are missing: " + ", ".join(sorted(missing_assets)))
    return source_root, assets


def _read_json(path, description):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"unable to read {description}: {error}") from error


def _validate_ham_kb_catalog(source_root, region_id, assets):
    catalog_path = f"regions/{region_id}/topics/catalog.json"
    catalog = _read_json(source_root / PurePosixPath(catalog_path), f"HAM KB {region_id} topic catalog")
    if not isinstance(catalog, dict) or not isinstance(catalog.get("topics"), list) or not catalog["topics"]:
        raise ValueError(f"HAM KB {region_id} topic catalog must contain a non-empty topics list")

    topic_ids = set()
    section_ids = set()
    section_paths = set()
    asset_paths = set(assets)
    for topic in catalog["topics"]:
        if not isinstance(topic, dict):
            raise ValueError(f"HAM KB {region_id} catalog contains an invalid topic")
        topic_id = topic.get("id")
        title = topic.get("title")
        sections = topic.get("sections")
        if not isinstance(topic_id, str) or not HAM_KB_REGION_ID.fullmatch(topic_id) or topic_id in topic_ids:
            raise ValueError(f"HAM KB {region_id} catalog contains an invalid or duplicate topic ID")
        if not isinstance(title, str) or not title.strip() or not isinstance(sections, list) or not sections:
            raise ValueError(f"HAM KB topic {topic_id!r} must have a title and sections")
        topic_ids.add(topic_id)
        for section in sections:
            if not isinstance(section, dict):
                raise ValueError(f"HAM KB topic {topic_id!r} contains an invalid article")
            section_id = section.get("id")
            section_title = section.get("title")
            section_path = section.get("path")
            match = HAM_KB_SECTION_PATH.fullmatch(section_path) if isinstance(section_path, str) else None
            if not isinstance(section_id, str) or not HAM_KB_REGION_ID.fullmatch(section_id) or section_id in section_ids:
                raise ValueError(f"HAM KB {region_id} catalog contains an invalid or duplicate article ID")
            if not isinstance(section_title, str) or not section_title.strip():
                raise ValueError(f"HAM KB article {section_id!r} has no title")
            if match is None or match.group(1) != region_id:
                raise ValueError(f"HAM KB article {section_id!r} has an invalid path")
            if section_path not in asset_paths:
                raise ValueError(f"HAM KB article {section_id!r} references a missing fragment: {section_path}")
            if section_path in section_paths:
                raise ValueError(f"HAM KB article fragment is listed more than once: {section_path}")
            section_ids.add(section_id)
            section_paths.add(section_path)

    article_paths = {
        path for path in assets
        if path.startswith(f"regions/{region_id}/topics/") and "/sections/" in path and path.endswith(".html")
    }
    unlisted_articles = article_paths.difference(section_paths)
    if unlisted_articles:
        raise ValueError(f"HAM KB {region_id} articles are not listed in the catalog: " + ", ".join(sorted(unlisted_articles)))
    return catalog


def _validate_ham_kb_region_index(source_root, assets):
    index = _read_json(source_root / "regions/index.json", "HAM KB region index")
    regions = index.get("regions") if isinstance(index, dict) else None
    default_region = index.get("defaultRegion") if isinstance(index, dict) else None
    if not isinstance(regions, list) or not regions:
        raise ValueError("HAM KB region index must contain a non-empty regions list")

    asset_paths = set(assets)
    region_ids = set()
    for region in regions:
        if not isinstance(region, dict):
            raise ValueError("HAM KB region index contains an invalid region")
        region_id = region.get("id")
        title = region.get("title")
        catalog = region.get("catalog")
        if not isinstance(region_id, str) or not HAM_KB_REGION_ID.fullmatch(region_id) or region_id in region_ids:
            raise ValueError("HAM KB region index contains an invalid or duplicate region ID")
        if not isinstance(title, str) or not title.strip():
            raise ValueError(f"HAM KB region {region_id!r} has no title")
        if catalog != f"regions/{region_id}/topics/catalog.json" or catalog not in asset_paths:
            raise ValueError(f"HAM KB region {region_id!r} references a missing or invalid catalog")
        region_ids.add(region_id)
        _validate_ham_kb_catalog(source_root, region_id, assets)

    packaged_region_ids = {
        match.group(1)
        for path in assets
        if (match := re.match(r"regions/([a-z0-9-]{1,24})/", path)) is not None
    }
    unindexed_regions = packaged_region_ids.difference(region_ids)
    if unindexed_regions:
        raise ValueError(
            "HAM KB contains regional content not listed in the region index: "
            + ", ".join(sorted(unindexed_regions))
        )
    if not isinstance(default_region, str) or default_region not in region_ids:
        raise ValueError("HAM KB default region must be present in the region index")
    return index


def package_wiki(source_root=DEFAULT_WIKI_SOURCE, output_directory=DEFAULT_WIKI_OUTPUT, manifest_metadata=None):
    source_root, output_directory = _validate_output_location(source_root, output_directory)
    assets = generate_wiki_assets.collect_assets(source_root)
    generate_wiki_assets.validate_catalog(source_root, assets)
    output_directory.parent.mkdir(parents=True, exist_ok=True)

    manifest = _with_manifest_metadata({
        "format": "dipstick-app-v1",
        "name": "Wiki",
        "version": "1.0.0",
        "gitUrl": WIKI_GIT_URL,
        "thumbnail": "thumbnail.svg",
        "description": "An offline guide to NanoVNA models, DipStick firmware, measurements, and ESP32 Companion setup.",
        "requiresLogin": False,
        "entry": "index.html",
    }, manifest_metadata)

    with tempfile.TemporaryDirectory(prefix=f".{output_directory.name}-", dir=output_directory.parent) as temp:
        staged_directory = Path(temp) / "app"
        staged_directory.mkdir()
        for asset in assets:
            source_path = source_root / PurePosixPath(asset.relative_path)
            destination_path = staged_directory / PurePosixPath(asset.relative_path)
            destination_path.parent.mkdir(parents=True, exist_ok=True)
            if source_path.suffix.lower() in {".html", ".css", ".js", ".json", ".svg"}:
                content = source_path.read_text(encoding="utf-8")
                rewritten = _rewrite_asset(source_path, asset.relative_path, content)
                destination_path.write_text(rewritten, encoding="utf-8", newline="")
            else:
                shutil.copyfile(source_path, destination_path)

        (staged_directory / "manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
            newline="",
        )
        (staged_directory / "thumbnail.svg").write_text(THUMBNAIL, encoding="utf-8", newline="")
        _preserve_app_readme(output_directory, staged_directory)

        if output_directory.exists():
            if output_directory.is_symlink() or not output_directory.is_dir():
                raise ValueError("Wiki application output exists and is not a directory")
            shutil.rmtree(output_directory)
        staged_directory.replace(output_directory)

    return manifest


def package_dipdesk(source_file=DEFAULT_DIPDESK_SOURCE, output_directory=DEFAULT_DIPDESK_OUTPUT, manifest_metadata=None):
    source_file = Path(source_file).resolve()
    output_directory = Path(output_directory)
    if not source_file.is_file():
        raise ValueError(f"DipDesk source is not a file: {source_file}")
    _, output_directory = _validate_output_location(source_file.parent, output_directory)
    output_directory.parent.mkdir(parents=True, exist_ok=True)

    manifest = _with_manifest_metadata({
        "format": "dipstick-app-v1",
        "name": "DipDesk",
        "version": "1.0.0",
        "gitUrl": DIPDESK_GIT_URL,
        "thumbnail": "thumbnail.svg",
        "description": "A NanoVNA-H4 workbench for antenna, filter, cable, saved-result, and calibration workflows.",
        "requiresLogin": True,
        "entry": "index.html",
    }, manifest_metadata)

    with tempfile.TemporaryDirectory(prefix=f".{output_directory.name}-", dir=output_directory.parent) as temp:
        staged_directory = Path(temp) / "app"
        staged_directory.mkdir()
        shutil.copyfile(source_file, staged_directory / "index.html")
        (staged_directory / "manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
            newline="",
        )
        (staged_directory / "thumbnail.svg").write_text(DIPDESK_THUMBNAIL, encoding="utf-8", newline="")
        _preserve_app_readme(output_directory, staged_directory)

        if output_directory.exists():
            if output_directory.is_symlink() or not output_directory.is_dir():
                raise ValueError("DipDesk application output exists and is not a directory")
            shutil.rmtree(output_directory)
        staged_directory.replace(output_directory)

    return manifest


def package_electrical_kb(
    source_root=DEFAULT_ELECTRICAL_KB_SOURCE,
    output_directory=DEFAULT_ELECTRICAL_KB_OUTPUT,
    manifest_metadata=None,
):
    source_root, output_directory = _validate_output_location(source_root, output_directory)
    source_root, assets = _collect_electrical_kb_assets(source_root)
    _validate_electrical_kb_catalog(source_root, assets)
    output_directory.parent.mkdir(parents=True, exist_ok=True)

    manifest = _with_manifest_metadata({
        "format": "dipstick-app-v1",
        "name": "Electrical KB",
        "version": "1.0.0",
        "gitUrl": ELECTRICAL_KB_GIT_URL,
        "thumbnail": "thumbnail.svg",
        "description": "An offline guide to circuits, components, semiconductors, measurements, and safe low-voltage projects.",
        "requiresLogin": False,
        "entry": "index.html",
    }, manifest_metadata)

    with tempfile.TemporaryDirectory(prefix=f".{output_directory.name}-", dir=output_directory.parent) as temp:
        staged_directory = Path(temp) / "app"
        staged_directory.mkdir()
        for relative_path in assets:
            source_path = source_root / PurePosixPath(relative_path)
            destination_path = staged_directory / PurePosixPath(relative_path)
            destination_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source_path, destination_path)

        (staged_directory / "manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
            newline="",
        )
        (staged_directory / "thumbnail.svg").write_text(ELECTRICAL_KB_THUMBNAIL, encoding="utf-8", newline="")
        _preserve_app_readme(output_directory, staged_directory)

        if output_directory.exists():
            if output_directory.is_symlink() or not output_directory.is_dir():
                raise ValueError("Electrical KB application output exists and is not a directory")
            shutil.rmtree(output_directory)
        staged_directory.replace(output_directory)

    return manifest


def package_ham_kb(source_root=DEFAULT_HAM_KB_SOURCE, output_directory=DEFAULT_HAM_KB_OUTPUT, manifest_metadata=None):
    source_root, output_directory = _validate_output_location(source_root, output_directory)
    source_root, assets = _collect_ham_kb_assets(source_root)
    _validate_ham_kb_region_index(source_root, assets)
    output_directory.parent.mkdir(parents=True, exist_ok=True)

    manifest = _with_manifest_metadata({
        "format": "dipstick-app-v1",
        "name": "HAM KB",
        "version": "1.0.0",
        "gitUrl": HAM_KB_GIT_URL,
        "thumbnail": "thumbnail.svg",
        "description": "An offline amateur-radio reference covering RF theory, equipment, operating practice, and regional guidance.",
        "requiresLogin": False,
        "entry": "index.html",
    }, manifest_metadata)

    with tempfile.TemporaryDirectory(prefix=f".{output_directory.name}-", dir=output_directory.parent) as temp:
        staged_directory = Path(temp) / "app"
        staged_directory.mkdir()
        for relative_path in assets:
            source_path = source_root / PurePosixPath(relative_path)
            destination_path = staged_directory / PurePosixPath(relative_path)
            destination_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source_path, destination_path)

        (staged_directory / "manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
            newline="",
        )
        (staged_directory / "thumbnail.svg").write_text(HAM_KB_THUMBNAIL, encoding="utf-8", newline="")
        _preserve_app_readme(output_directory, staged_directory)

        if output_directory.exists():
            if output_directory.is_symlink() or not output_directory.is_dir():
                raise ValueError("HAM KB application output exists and is not a directory")
            shutil.rmtree(output_directory)
        staged_directory.replace(output_directory)

    return manifest


def main(argv=None):
    parser = argparse.ArgumentParser(description="Package the source wikis and applications as SD card applications.")
    parser.add_argument(
        "--ham-kb-only",
        action="store_true",
        help="package only HAM KB instead of regenerating every SD application",
    )
    parser.add_argument("--wiki-source", type=Path, default=DEFAULT_WIKI_SOURCE)
    parser.add_argument("--wiki-output-dir", type=Path, default=DEFAULT_WIKI_OUTPUT)
    parser.add_argument("--dipdesk-source", type=Path, default=DEFAULT_DIPDESK_SOURCE)
    parser.add_argument("--dipdesk-output-dir", type=Path, default=DEFAULT_DIPDESK_OUTPUT)
    parser.add_argument("--electrical-kb-source", type=Path, default=DEFAULT_ELECTRICAL_KB_SOURCE)
    parser.add_argument("--electrical-kb-output-dir", type=Path, default=DEFAULT_ELECTRICAL_KB_OUTPUT)
    parser.add_argument("--ham-kb-source", type=Path, default=DEFAULT_HAM_KB_SOURCE)
    parser.add_argument("--ham-kb-output-dir", type=Path, default=DEFAULT_HAM_KB_OUTPUT)
    args = parser.parse_args(argv)
    if args.ham_kb_only:
        package_ham_kb(args.ham_kb_source, args.ham_kb_output_dir)
        print(f"Packaged HAM KB at {args.ham_kb_output_dir}")
        return

    package_wiki(args.wiki_source, args.wiki_output_dir)
    package_dipdesk(args.dipdesk_source, args.dipdesk_output_dir)
    package_electrical_kb(args.electrical_kb_source, args.electrical_kb_output_dir)
    package_ham_kb(args.ham_kb_source, args.ham_kb_output_dir)
    print(f"Packaged Wiki at {args.wiki_output_dir}")
    print(f"Packaged DipDesk at {args.dipdesk_output_dir}")
    print(f"Packaged Electrical KB at {args.electrical_kb_output_dir}")
    print(f"Packaged HAM KB at {args.ham_kb_output_dir}")


if __name__ == "__main__":
    main()