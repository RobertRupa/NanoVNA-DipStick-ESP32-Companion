import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from build_webflasher import FACTORY_IMAGES, build_site

PAYLOAD = b"factory-image"


def release(tag, date, chips, **kwargs):
    return {
        "tag_name": tag, "html_url": f"https://github.com/example/repo/releases/tag/{tag}",
        "published_at": date, "draft": False, "prerelease": False,
        "assets": [{"name": FACTORY_IMAGES[chip], "state": "uploaded",
                    "size": len(PAYLOAD), "digest": "sha256:" + hashlib.sha256(PAYLOAD).hexdigest()}
                   for chip in chips], **kwargs,
    }


def download(repo, tag, assets, directory):
    for name in assets:
        (directory / name).write_bytes(PAYLOAD)


class BuildWebFlasherTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "source"
        self.source.mkdir()
        (self.source / "manifest.json").write_text(json.dumps({"name": "NanoVNA", "version": "unbuilt"}))
        self.output = self.root / "site"

    def build(self, releases, downloader=download):
        build_site(self.source, self.output, "example/repo", "main", "abcdef123456789", releases, downloader)

    def test_select_latest_and_preserve_older_chip_sets(self):
        self.build([
            release("v0.1.3", "2026-01-01", ["ESP32-C3"]),
            release("v0.5.1", "2026-02-01", list(FACTORY_IMAGES)),
            release("v0.6.0", "2026-03-01", ["ESP32-C3"], prerelease=True),
            release("v0.7.0", "2026-04-01", ["ESP32-C3"], draft=True),
            release("v0.8.0", "2026-05-01", []),
        ])
        catalog = json.loads((self.output / "releases.json").read_text())
        self.assertEqual([r["tag"] for r in catalog["releases"]], ["v0.5.1", "v0.1.3"])
        self.assertEqual(catalog["build"]["commit"], "abcdef123456789")
        self.assertFalse((self.output / "manifest.json").exists())
        for entry in catalog["releases"]:
            path = self.output / entry["manifest"]
            manifest = json.loads(path.read_text())
            self.assertEqual(manifest["version"], entry["tag"])
            self.assertEqual(len(manifest["builds"]), 4 if entry["tag"] == "v0.5.1" else 1)
            for build in manifest["builds"]:
                part = build["parts"][0]
                self.assertEqual(part["offset"], 0)
                self.assertEqual((path.parent / part["path"]).read_bytes(), PAYLOAD)

    def test_reject_truncated_download(self):
        with self.assertRaisesRegex(ValueError, "truncated"):
            self.build([release("v1.0", "2026-01-01", ["ESP32-C3"])],
                       lambda repo, tag, assets, directory: None)
        self.assertFalse((self.output / "releases.json").exists())

    def test_reject_bad_digest(self):
        def corrupt(repo, tag, assets, directory):
            for name in assets:
                (directory / name).write_bytes(b"x" * len(PAYLOAD))
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.build([release("v1.0", "2026-01-01", ["ESP32-C3"])], corrupt)

    def test_reject_empty_catalog(self):
        with self.assertRaisesRegex(ValueError, "No published"):
            self.build([])


if __name__ == "__main__":
    unittest.main()
