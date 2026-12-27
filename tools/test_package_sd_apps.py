import json
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from html.parser import HTMLParser
from pathlib import Path, PurePosixPath
from unittest import mock
from urllib.parse import unquote, urljoin, urlsplit


TOOLS_ROOT = Path(__file__).resolve().parent
REPOSITORY_ROOT = TOOLS_ROOT.parent
sys.path.insert(0, str(TOOLS_ROOT))
import generate_wiki_assets
import package_sd_apps


EXPECTED_APP_GIT_URLS = {
    "wiki": "https://github.com/RobertRupa/NanoVNA-DipStick-Wiki",
    "electrical-kb": "https://github.com/RobertRupa/NanoVNA-DipStick-Electrical-KB",
    "ham-kb": "https://github.com/RobertRupa/NanoVNA-DipStick-HAM-KB",
    "dipdesk": "https://github.com/RobertRupa/NanoVNA-DipStick-SD-DipDesk",
}


class ResourceLinks(HTMLParser):
    def __init__(self):
        super().__init__()
        self.links = []

    def handle_starttag(self, tag, attributes):
        for key, value in attributes:
            if key in {"href", "src"} and value:
                self.links.append(value)


class AppResourceLinks(HTMLParser):
    def __init__(self):
        super().__init__()
        self.links = []

    def handle_starttag(self, tag, attributes):
        attributes = dict(attributes)
        if tag == "link" and attributes.get("href"):
            self.links.append(attributes["href"])
        if attributes.get("src"):
            self.links.append(attributes["src"])


class ImageResources(HTMLParser):
    def __init__(self):
        super().__init__()
        self.images = []

    def handle_starttag(self, tag, attributes):
        if tag != "img":
            return
        attributes = dict(attributes)
        alt = attributes.get("alt", "")
        if attributes.get("src"):
            self.images.append((attributes["src"], alt))
        for candidate in attributes.get("srcset", "").split(","):
            source = candidate.strip().split()
            if source:
                self.images.append((source[0], alt))


class PackageSdAppsTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)

    def assert_source_url(self, app_id, manifest):
        git_url = manifest.get("gitUrl")
        parsed_url = urlsplit(git_url or "")
        self.assertEqual(git_url, EXPECTED_APP_GIT_URLS[app_id])
        self.assertEqual(parsed_url.scheme, "https")
        self.assertEqual(parsed_url.netloc, "github.com")
        self.assertEqual(len(parsed_url.path.strip("/").split("/")), 2)
        self.assertFalse(parsed_url.query or parsed_url.fragment)

    def test_checked_in_manifests_have_valid_source_urls(self):
        for app_id, expected_url in EXPECTED_APP_GIT_URLS.items():
            with self.subTest(app_id=app_id):
                manifest_path = REPOSITORY_ROOT / "sdcard/companion/apps" / app_id / "manifest.json"
                manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
                self.assertEqual(manifest["format"], "dipstick-app-v1")
                self.assertEqual(manifest["gitUrl"], expected_url)
                self.assert_source_url(app_id, manifest)

    def setUp_wiki(self):
        self.output = Path(self.temporary_directory.name) / "wiki"
        self.manifest = package_sd_apps.package_wiki(
            REPOSITORY_ROOT / "docs/wiki",
            self.output,
        )
        self.resource_root = "https://device.invalid/api/v1/app-resources/wiki/"

    def test_manifest_and_all_source_assets_are_packaged(self):
        self.setUp_wiki()
        manifest = json.loads((self.output / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest, self.manifest)
        self.assertEqual(manifest["format"], "dipstick-app-v1")
        self.assertEqual(manifest["name"], "Wiki")
        self.assert_source_url("wiki", manifest)
        self.assertEqual(self.output.name, "wiki")
        self.assertFalse(manifest["requiresLogin"])
        self.assertTrue((self.output / manifest["entry"]).is_file())
        self.assertTrue((self.output / manifest["thumbnail"]).is_file())

        source_assets = generate_wiki_assets.collect_assets(REPOSITORY_ROOT / "docs/wiki")
        for asset in source_assets:
            self.assertTrue((self.output / PurePosixPath(asset.relative_path)).is_file(), asset.relative_path)
        self.assertEqual(
            (self.output / "thumbnail.svg").read_text(encoding="utf-8"),
            package_sd_apps.THUMBNAIL,
        )

    def test_entry_layout_catalog_and_articles_resolve_through_app_resource_route(self):
        self.setUp_wiki()
        html_paths = [
            self.output / "index.html",
            self.output / "theme/layout.html",
            *sorted((self.output / "topics").glob("**/sections/*.html")),
        ]
        for html_path in html_paths:
            parser = ResourceLinks()
            parser.feed(html_path.read_text(encoding="utf-8"))
            for link in parser.links:
                parsed_link = urlsplit(link)
                if parsed_link.scheme or parsed_link.netloc or link.startswith("#") or link == "/":
                    continue
                self.assertFalse(link.startswith("/wiki/"), f"absolute wiki path in {html_path}: {link}")
                resolved = urljoin(self.resource_root + "index.html", link)
                resolved_path = urlsplit(resolved).path
                self.assertTrue(resolved_path.startswith("/api/v1/app-resources/wiki/"), link)
                relative_path = unquote(resolved_path.removeprefix("/api/v1/app-resources/wiki/"))
                self.assertNotIn("..", PurePosixPath(relative_path).parts)
                self.assertTrue((self.output / PurePosixPath(relative_path)).is_file(), link)

        catalog = json.loads((self.output / "topics/catalog.json").read_text(encoding="utf-8"))
        for topic in catalog["topics"]:
            for section in topic["sections"]:
                self.assertTrue((self.output / PurePosixPath(section["path"])).is_file(), section["path"])

    def test_wiki_images_are_local_accessible_and_have_alt_text(self):
        self.setUp_wiki()
        resource_prefix = "/api/v1/app-resources/wiki/"
        app_document_url = self.resource_root + "index.html"

        for html_path in sorted(self.output.rglob("*.html")):
            parser = ImageResources()
            parser.feed(html_path.read_text(encoding="utf-8"))
            for source, alt in parser.images:
                parsed_source = urlsplit(source)
                self.assertFalse(parsed_source.scheme or parsed_source.netloc, source)
                self.assertTrue(alt.strip(), f"missing image alt text in {html_path}: {source}")
                resolved = urljoin(app_document_url, source)
                resolved_path = urlsplit(resolved).path
                self.assertTrue(resolved_path.startswith(resource_prefix), source)
                relative_path = unquote(resolved_path.removeprefix(resource_prefix))
                self.assertNotIn("..", PurePosixPath(relative_path).parts)
                self.assertTrue((self.output / PurePosixPath(relative_path)).is_file(), source)

    def test_raster_wiki_media_has_complete_attributions_in_both_editions(self):
        required_fields = {
            "file", "author", "title", "sourceUrl", "license", "licenseVersion",
            "requirements", "changes",
        }
        raster_extensions = {".jpg", ".jpeg", ".png", ".webp"}

        for edition in ("wiki", "wiki-fallback"):
            source_root = REPOSITORY_ROOT / "docs" / edition
            media_root = source_root / "assets" / "media"
            raster_assets = {
                path.relative_to(source_root).as_posix()
                for path in media_root.rglob("*")
                if path.is_file() and path.suffix.lower() in raster_extensions
            }
            attribution_path = media_root / "attributions.json"
            if not raster_assets and not attribution_path.exists():
                continue

            self.assertTrue(attribution_path.is_file(), edition)
            entries = json.loads(attribution_path.read_text(encoding="utf-8"))
            self.assertIsInstance(entries, list, edition)
            by_file = {entry.get("file"): entry for entry in entries}
            self.assertEqual(set(by_file), raster_assets, edition)
            for relative_path, entry in by_file.items():
                self.assertTrue(required_fields.issubset(entry), (edition, relative_path))
                for field in ("author", "title", "sourceUrl", "license", "licenseVersion"):
                    self.assertIsInstance(entry[field], str, (edition, relative_path, field))
                    self.assertTrue(entry[field].strip(), (edition, relative_path, field))
                source_url = urlsplit(entry["sourceUrl"])
                self.assertEqual(source_url.scheme, "https", (edition, relative_path))
                self.assertTrue(source_url.netloc, (edition, relative_path))
                self.assertIsInstance(entry["requirements"], list, (edition, relative_path))
                self.assertIsInstance(entry["changes"], list, (edition, relative_path))
                self.assertTrue((source_root / PurePosixPath(relative_path)).is_file(), (edition, relative_path))

    def test_script_uses_application_resource_prefix_and_package_has_no_wiki_absolute_paths(self):
        self.setUp_wiki()
        script = (self.output / "assets/js/wiki.js").read_text(encoding="utf-8")
        self.assertIn('new URL("../../", document.currentScript.src).href', script)
        script_url = self.resource_root + "assets/js/wiki.js"
        self.assertEqual(urljoin(script_url, "../../"), self.resource_root)

        for path in self.output.rglob("*"):
            if path.is_file() and path.suffix.lower() in {".html", ".css", ".js", ".json", ".svg"}:
                self.assertNotIn("/wiki/", path.read_text(encoding="utf-8"), str(path))

    def test_packaging_is_deterministic(self):
        self.setUp_wiki()
        before = {
            path.relative_to(self.output).as_posix(): path.read_bytes()
            for path in self.output.rglob("*") if path.is_file()
        }
        package_sd_apps.package_wiki(REPOSITORY_ROOT / "docs/wiki", self.output)
        after = {
            path.relative_to(self.output).as_posix(): path.read_bytes()
            for path in self.output.rglob("*") if path.is_file()
        }
        self.assertEqual(before, after)

    def test_electrical_kb_manifest_and_all_source_assets_are_packaged(self):
        source_root = REPOSITORY_ROOT / "docs/electrical-kb"
        output = Path(self.temporary_directory.name) / "electrical-kb"
        manifest = package_sd_apps.package_electrical_kb(source_root, output)
        packaged_manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))

        self.assertEqual(packaged_manifest, manifest)
        self.assertEqual(manifest["format"], "dipstick-app-v1")
        self.assertEqual(manifest["name"], "Electrical KB")
        self.assert_source_url("electrical-kb", manifest)
        self.assertFalse(manifest["requiresLogin"])
        self.assertEqual(manifest["entry"], "index.html")
        self.assertTrue((output / manifest["entry"]).is_file())
        self.assertTrue((output / manifest["thumbnail"]).is_file())
        self.assertEqual(
            (output / "thumbnail.svg").read_text(encoding="utf-8"),
            package_sd_apps.ELECTRICAL_KB_THUMBNAIL,
        )

        source_assets = {
            path.relative_to(source_root).as_posix()
            for path in source_root.rglob("*") if path.is_file()
        }
        packaged_assets = {
            path.relative_to(output).as_posix()
            for path in output.rglob("*") if path.is_file()
        } - {"manifest.json", "thumbnail.svg"}
        self.assertEqual(packaged_assets, source_assets)
        for svg_path in output.rglob("*.svg"):
            ET.parse(svg_path)

    def test_electrical_kb_resources_and_articles_resolve_inside_its_app_route(self):
        source_root = REPOSITORY_ROOT / "docs/electrical-kb"
        output = Path(self.temporary_directory.name) / "electrical-kb"
        manifest = package_sd_apps.package_electrical_kb(source_root, output)
        resource_root = "https://device.invalid/api/v1/app-resources/electrical-kb/"
        html_paths = [
            output / "index.html",
            output / "theme/layout.html",
            *sorted((output / "topics").glob("**/sections/*.html")),
        ]

        for html_path in html_paths:
            parser = ResourceLinks()
            parser.feed(html_path.read_text(encoding="utf-8"))
            for link in parser.links:
                parsed_link = urlsplit(link)
                self.assertFalse(parsed_link.scheme or parsed_link.netloc, link)
                if link.startswith("#") or link == "/":
                    continue
                resolved = urljoin(resource_root + manifest["entry"], link)
                resolved_path = urlsplit(resolved).path
                prefix = "/api/v1/app-resources/electrical-kb/"
                self.assertTrue(resolved_path.startswith(prefix), link)
                relative_path = unquote(resolved_path.removeprefix(prefix))
                self.assertNotIn("..", PurePosixPath(relative_path).parts)
                self.assertTrue((output / PurePosixPath(relative_path)).is_file(), link)

        catalog = json.loads((output / "topics/catalog.json").read_text(encoding="utf-8"))
        listed_articles = set()
        for topic in catalog["topics"]:
            for section in topic["sections"]:
                listed_articles.add(section["path"])
                self.assertTrue((output / PurePosixPath(section["path"])).is_file(), section["path"])
        source_articles = {
            path.relative_to(output).as_posix()
            for path in (output / "topics").glob("**/sections/*.html")
        }
        self.assertEqual(listed_articles, source_articles)

        script = (output / "assets/js/kb.js").read_text(encoding="utf-8")
        self.assertIn('new URL("./", document.baseURI)', script)
        self.assertNotIn("window.location.origin", script)
        self.assertNotIn("/api/", script)
        self.assertNotIn("postMessage", script)

        for path in output.rglob("*"):
            if path.is_file() and path.name != "manifest.json" and path.suffix.lower() in {".html", ".css", ".js", ".json", ".svg"}:
                content = path.read_text(encoding="utf-8")
                self.assertNotRegex(content, r"https?://(?!(?:www\.w3\.org/2000/svg))", str(path))

    def test_electrical_kb_packaging_is_deterministic(self):
        source_root = REPOSITORY_ROOT / "docs/electrical-kb"
        output = Path(self.temporary_directory.name) / "electrical-kb"
        package_sd_apps.package_electrical_kb(source_root, output)
        before = {
            path.relative_to(output).as_posix(): path.read_bytes()
            for path in output.rglob("*") if path.is_file()
        }
        package_sd_apps.package_electrical_kb(source_root, output)
        after = {
            path.relative_to(output).as_posix(): path.read_bytes()
            for path in output.rglob("*") if path.is_file()
        }
        self.assertEqual(before, after)

    def test_electrical_kb_packager_refuses_to_replace_a_symlink_output(self):
        source_root = REPOSITORY_ROOT / "docs/electrical-kb"
        target = Path(self.temporary_directory.name) / "preserved-electrical"
        target.mkdir()
        sentinel = target / "sentinel.txt"
        sentinel.write_text("keep", encoding="utf-8")
        output = Path(self.temporary_directory.name) / "electrical-kb-link"
        output.symlink_to(target, target_is_directory=True)

        with self.assertRaisesRegex(ValueError, "symbolic link"):
            package_sd_apps.package_electrical_kb(source_root, output)
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")

    def test_ham_kb_manifest_and_all_source_assets_are_packaged(self):
        source_root = REPOSITORY_ROOT / "docs/ham-kb"
        output = Path(self.temporary_directory.name) / "ham-kb"
        manifest = package_sd_apps.package_ham_kb(source_root, output)
        packaged_manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))

        self.assertEqual(packaged_manifest, manifest)
        self.assertEqual(manifest["format"], "dipstick-app-v1")
        self.assertEqual(manifest["name"], "HAM KB")
        self.assert_source_url("ham-kb", manifest)
        self.assertFalse(manifest["requiresLogin"])
        self.assertEqual(manifest["entry"], "index.html")
        self.assertTrue((output / manifest["entry"]).is_file())
        self.assertTrue((output / manifest["thumbnail"]).is_file())
        self.assertEqual(
            (output / "thumbnail.svg").read_text(encoding="utf-8"),
            package_sd_apps.HAM_KB_THUMBNAIL,
        )

        source_assets = {
            path.relative_to(source_root).as_posix()
            for path in source_root.rglob("*") if path.is_file()
        }
        packaged_assets = {
            path.relative_to(output).as_posix()
            for path in output.rglob("*") if path.is_file()
        } - {"manifest.json", "thumbnail.svg"}
        self.assertEqual(packaged_assets, source_assets)
        for svg_path in output.rglob("*.svg"):
            ET.parse(svg_path)

    def test_ham_kb_local_resources_and_indexed_articles_resolve_in_the_app_route(self):
        source_root = REPOSITORY_ROOT / "docs/ham-kb"
        output = Path(self.temporary_directory.name) / "ham-kb"
        package_sd_apps.package_ham_kb(source_root, output)
        resource_root = "https://device.invalid/api/v1/app-resources/ham-kb/"
        html_paths = [
            output / "index.html",
            output / "theme/layout.html",
            *sorted((output / "regions").glob("**/sections/*.html")),
        ]

        for html_path in html_paths:
            parser = AppResourceLinks()
            parser.feed(html_path.read_text(encoding="utf-8"))
            for link in parser.links:
                parsed_link = urlsplit(link)
                self.assertFalse(parsed_link.scheme or parsed_link.netloc, link)
                resolved = urljoin(resource_root + "index.html", link)
                resolved_path = urlsplit(resolved).path
                prefix = "/api/v1/app-resources/ham-kb/"
                self.assertTrue(resolved_path.startswith(prefix), link)
                relative_path = unquote(resolved_path.removeprefix(prefix))
                self.assertNotIn("..", PurePosixPath(relative_path).parts)
                self.assertTrue((output / PurePosixPath(relative_path)).is_file(), link)

        index = json.loads((output / "regions/index.json").read_text(encoding="utf-8"))
        region_ids = {region["id"] for region in index["regions"]}
        self.assertIn(index["defaultRegion"], region_ids)
        self.assertEqual(region_ids, {path.name for path in (output / "regions").iterdir() if path.is_dir()})
        for region in index["regions"]:
            catalog_path = region["catalog"]
            self.assertTrue((output / PurePosixPath(catalog_path)).is_file(), catalog_path)
            catalog = json.loads((output / PurePosixPath(catalog_path)).read_text(encoding="utf-8"))
            listed = set()
            for topic in catalog["topics"]:
                for article in topic["sections"]:
                    listed.add(article["path"])
                    self.assertTrue((output / PurePosixPath(article["path"])).is_file(), article["path"])
            actual = {
                path.relative_to(output).as_posix()
                for path in (output / "regions" / region["id"] / "topics").glob("**/sections/*.html")
            }
            self.assertEqual(listed, actual)

        script = (output / "assets/js/ham-kb.js").read_text(encoding="utf-8")
        self.assertIn('new URL("./", document.baseURI)', script)
        self.assertIn('fetchText(REGION_INDEX_PATH', script)
        self.assertIn("The local region index contains an invalid region.", script)
        self.assertNotIn("window.location.origin", script)
        self.assertNotIn("postMessage", script)

    def test_ham_kb_rejects_an_indexed_region_with_a_missing_catalog(self):
        source_root = Path(self.temporary_directory.name) / "ham-kb-source"
        shutil.copytree(REPOSITORY_ROOT / "docs/ham-kb", source_root)
        (source_root / "regions/global/topics/catalog.json").unlink()
        output = Path(self.temporary_directory.name) / "ham-kb-output"

        with self.assertRaisesRegex(ValueError, "missing or invalid catalog"):
            package_sd_apps.package_ham_kb(source_root, output)

    def test_ham_kb_rejects_regional_content_not_listed_in_the_index(self):
        source_root = Path(self.temporary_directory.name) / "ham-kb-source"
        shutil.copytree(REPOSITORY_ROOT / "docs/ham-kb", source_root)
        unindexed_catalog = source_root / "regions/xx/topics/catalog.json"
        unindexed_catalog.parent.mkdir(parents=True)
        unindexed_catalog.write_text('{"topics": []}\n', encoding="utf-8")
        output = Path(self.temporary_directory.name) / "ham-kb-output"

        with self.assertRaisesRegex(ValueError, "not listed in the region index"):
            package_sd_apps.package_ham_kb(source_root, output)

    def test_ham_kb_packaging_is_deterministic(self):
        source_root = REPOSITORY_ROOT / "docs/ham-kb"
        output = Path(self.temporary_directory.name) / "ham-kb"
        package_sd_apps.package_ham_kb(source_root, output)
        before = {
            path.relative_to(output).as_posix(): path.read_bytes()
            for path in output.rglob("*") if path.is_file()
        }
        package_sd_apps.package_ham_kb(source_root, output)
        after = {
            path.relative_to(output).as_posix(): path.read_bytes()
            for path in output.rglob("*") if path.is_file()
        }
        self.assertEqual(before, after)

    def test_ham_kb_packager_refuses_to_replace_a_symlink_output(self):
        target = Path(self.temporary_directory.name) / "preserved-ham-kb"
        target.mkdir()
        sentinel = target / "sentinel.txt"
        sentinel.write_text("keep", encoding="utf-8")
        output = Path(self.temporary_directory.name) / "ham-kb-link"
        output.symlink_to(target, target_is_directory=True)

        with self.assertRaisesRegex(ValueError, "symbolic link"):
            package_sd_apps.package_ham_kb(REPOSITORY_ROOT / "docs/ham-kb", output)
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")

    def test_ham_kb_only_cli_does_not_regenerate_other_apps(self):
        output = Path(self.temporary_directory.name) / "ham-kb-cli"
        with (
            mock.patch.object(package_sd_apps, "package_wiki") as wiki,
            mock.patch.object(package_sd_apps, "package_dipdesk") as dipdesk,
            mock.patch.object(package_sd_apps, "package_electrical_kb") as electrical_kb,
        ):
            package_sd_apps.main([
                "--ham-kb-only",
                "--ham-kb-source", str(REPOSITORY_ROOT / "docs/ham-kb"),
                "--ham-kb-output-dir", str(output),
            ])

        self.assertTrue((output / "manifest.json").is_file())
        wiki.assert_not_called()
        dipdesk.assert_not_called()
        electrical_kb.assert_not_called()

    def test_dipdesk_package_is_private_and_tracks_canonical_source(self):
        output = Path(self.temporary_directory.name) / "dipdesk"
        manifest = package_sd_apps.package_dipdesk(REPOSITORY_ROOT / "main/dipdesk.html", output)

        self.assertEqual(manifest["format"], "dipstick-app-v1")
        self.assertEqual(manifest["name"], "DipDesk")
        self.assert_source_url("dipdesk", manifest)
        self.assertTrue(manifest["requiresLogin"])
        self.assertEqual(manifest["entry"], "index.html")
        self.assertTrue((output / manifest["thumbnail"]).is_file())
        self.assertEqual(
            (output / "index.html").read_bytes(),
            (REPOSITORY_ROOT / "main/dipdesk.html").read_bytes(),
        )
        readme = output / "README.md"
        readme.write_text("App-specific documentation.\n", encoding="utf-8")
        package_sd_apps.package_dipdesk(REPOSITORY_ROOT / "main/dipdesk.html", output)
        self.assertEqual(readme.read_text(encoding="utf-8"), "App-specific documentation.\n")

    def test_packager_refuses_to_replace_a_symlink_output(self):
        target = Path(self.temporary_directory.name) / "preserved"
        target.mkdir()
        sentinel = target / "sentinel.txt"
        sentinel.write_text("keep", encoding="utf-8")
        output = Path(self.temporary_directory.name) / "dipdesk-link"
        output.symlink_to(target, target_is_directory=True)

        with self.assertRaisesRegex(ValueError, "symbolic link"):
            package_sd_apps.package_dipdesk(REPOSITORY_ROOT / "main/dipdesk.html", output)
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")


if __name__ == "__main__":
    unittest.main()