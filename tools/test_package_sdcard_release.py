import tempfile
import unittest
import zipfile
from pathlib import Path

from tools.package_sdcard_release import package_sdcard


class PackageSdcardReleaseTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self.temp_dir.name)
        self.sdcard = self.root / "sdcard"
        self.sdcard.mkdir()

    def tearDown(self):
        self.temp_dir.cleanup()

    def test_archive_contains_card_files_at_the_archive_root(self):
        (self.sdcard / "README.md").write_text("Card setup\n", encoding="utf-8")
        nested_dir = self.sdcard / "companion" / "apps" / "demo"
        nested_dir.mkdir(parents=True)
        (nested_dir / "index.html").write_text("<main>Demo</main>\n", encoding="utf-8")
        (self.sdcard / ".metadata").write_text("included\n", encoding="utf-8")
        archive_path = self.root / "release" / "sdcard.zip"

        file_count = package_sdcard(self.sdcard, archive_path)

        self.assertEqual(3, file_count)
        with zipfile.ZipFile(archive_path) as archive:
            self.assertIsNone(archive.testzip())
            self.assertIn("README.md", archive.namelist())
            self.assertIn("companion/apps/demo/index.html", archive.namelist())
            self.assertIn(".metadata", archive.namelist())
            self.assertNotIn("sdcard/README.md", archive.namelist())
            self.assertEqual("Card setup\n", archive.read("README.md").decode("utf-8"))

    def test_archive_rejects_empty_source(self):
        with self.assertRaisesRegex(ValueError, "contains no files"):
            package_sdcard(self.sdcard, self.root / "sdcard.zip")

    def test_archive_rejects_symlinks(self):
        target = self.root / "outside.txt"
        target.write_text("outside\n", encoding="utf-8")
        (self.sdcard / "external.txt").symlink_to(target)

        with self.assertRaisesRegex(ValueError, "Symlinks are not supported"):
            package_sdcard(self.sdcard, self.root / "sdcard.zip")

    def test_archive_output_must_be_outside_source(self):
        (self.sdcard / "file.txt").write_text("content\n", encoding="utf-8")

        with self.assertRaisesRegex(ValueError, "outside the source directory"):
            package_sdcard(self.sdcard, self.sdcard / "sdcard.zip")


if __name__ == "__main__":
    unittest.main()