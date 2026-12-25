import json
import sys
import tempfile
import unittest
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_wiki_assets


class GenerateWikiAssetsTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)
        self.root = Path(self.temporary_directory.name) / "wiki"
        self.write_file("index.html", "<main>Wiki</main>")
        self.write_file("theme/layout.html", "<main id='wiki-content'></main>")
        self.write_file("theme/default.css", ":root { color-scheme: light dark; }")
        self.write_file("assets/css/style.css", "body { margin: 0; }")
        self.write_file("assets/js/wiki.js", "window.wikiReady = true;")
        self.write_file("assets/media/first.svg", "<svg xmlns='http://www.w3.org/2000/svg'></svg>")
        self.write_file(
            "topics/rf/sections/first.html",
            '<section id="first"><h2>First</h2><p>RF basics</p></section>',
        )
        self.write_catalog([
            {
                "id": "first",
                "title": "First section",
                "path": "topics/rf/sections/first.html",
            }
        ])

    def write_file(self, relative_path, content):
        path = self.root / relative_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def write_catalog(self, sections):
        self.write_file(
            "topics/catalog.json",
            json.dumps(
                {"topics": [{"id": "rf", "title": "RF", "sections": sections}]},
                ensure_ascii=False,
            ),
        )

    def test_recognizes_supported_assets_and_mime_types(self):
        self.write_file("notes.txt", "not embedded")

        assets = generate_wiki_assets.collect_assets(self.root)
        by_path = {asset.relative_path: asset for asset in assets}

        self.assertNotIn("notes.txt", by_path)
        self.assertEqual(by_path["index.html"].uri, "/wiki")
        self.assertEqual(by_path["index.html"].mime_type, "text/html")
        self.assertEqual(by_path["assets/css/style.css"].mime_type, "text/css")
        self.assertEqual(by_path["assets/js/wiki.js"].mime_type, "application/javascript")
        self.assertEqual(by_path["assets/media/first.svg"].mime_type, "image/svg+xml")
        self.assertEqual(by_path["topics/catalog.json"].mime_type, "application/json")

    def test_asset_symbols_and_uris_are_unique_for_equal_basenames(self):
        self.write_file("topics/one/sections/overview.html", "<section id='one'></section>")
        self.write_file("topics/two/sections/overview.html", "<section id='two'></section>")

        assets = generate_wiki_assets.collect_assets(self.root)

        self.assertEqual(len({asset.uri for asset in assets}), len(assets))
        self.assertEqual(len({asset.symbol for asset in assets}), len(assets))

    def test_validates_catalog_completeness_and_rejects_unreferenced_articles(self):
        self.write_file("topics/rf/sections/orphan.html", "<section id='orphan'></section>")

        with self.assertRaisesRegex(ValueError, "not listed in the catalog"):
            generate_wiki_assets.generate(self.root, self.root.parent / "build")

    def test_rejects_catalog_paths_outside_wiki_root(self):
        outside = Path(self.temporary_directory.name) / "outside.html"
        outside.write_text("<section id='outside'></section>", encoding="utf-8")
        link = self.root / "topics/rf/sections/outside.html"
        link.symlink_to(outside)
        self.write_catalog([
            {
                "id": "outside",
                "title": "Outside",
                "path": "topics/rf/sections/outside.html",
            }
        ])

        with self.assertRaisesRegex(ValueError, "outside the wiki source root"):
            generate_wiki_assets.generate(self.root, self.root.parent / "build")

    def test_rejects_fragments_with_scripts_or_external_resources(self):
        self.write_file(
            "topics/rf/sections/first.html",
            '<section id="first"><script>alert(1)</script></section>',
        )

        with self.assertRaisesRegex(ValueError, "scripts"):
            generate_wiki_assets.generate(self.root, self.root.parent / "build")

    def test_rejects_external_fragment_resources(self):
        self.write_file(
            "topics/rf/sections/first.html",
            '<section id="first"><img src="https://example.com/image.png"></section>',
        )

        with self.assertRaisesRegex(ValueError, "external resource"):
            generate_wiki_assets.generate(self.root, self.root.parent / "build")

    def test_generates_embedded_manifest_and_staged_files_outside_sources(self):
        output = self.root.parent / "build"

        assets = generate_wiki_assets.generate(self.root, output)

        self.assertTrue((output / "wiki_assets.c").is_file())
        self.assertTrue((output / "wiki_assets.cmake").is_file())
        generated_c = (output / "wiki_assets.c").read_text(encoding="utf-8")
        generated_cmake = (output / "wiki_assets.cmake").read_text(encoding="utf-8")
        self.assertIn("wiki_assets", generated_c)
        self.assertIn("/wiki/topics/catalog.json", generated_c)
        self.assertIn("WIKI_ASSET_EMBED_FILES", generated_cmake)
        for asset in assets:
            self.assertTrue((output / "embedded" / asset.embed_name).is_file())

    def test_rejects_output_directory_inside_wiki_sources(self):
        with self.assertRaisesRegex(ValueError, "must be outside the wiki source root"):
            generate_wiki_assets.generate(self.root, self.root / "build")


if __name__ == "__main__":
    unittest.main()