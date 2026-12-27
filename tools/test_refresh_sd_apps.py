import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS_ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_ROOT))
import refresh_sd_apps


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
EXPECTED_APP_GIT_URLS = {
    "wiki": "https://github.com/RobertRupa/NanoVNA-DipStick-Wiki",
    "electrical-kb": "https://github.com/RobertRupa/NanoVNA-DipStick-Electrical-KB",
    "ham-kb": "https://github.com/RobertRupa/NanoVNA-DipStick-HAM-KB",
    "dipdesk": "https://github.com/RobertRupa/NanoVNA-DipStick-SD-DipDesk",
}


class RefreshSdAppsTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)
        self.apps_root = Path(self.temporary_directory.name) / "apps"
        self.apps_root.mkdir()
        shutil.copyfile(REPOSITORY_ROOT / "sdcard/companion/apps/manifest.json", self.apps_root / "manifest.json")
        self.sources_root = Path(self.temporary_directory.name) / "sources"
        self.sources_root.mkdir()
        for app_id in refresh_sd_apps.APP_DEFINITIONS:
            shutil.copytree(REPOSITORY_ROOT / "sdcard/companion/apps" / app_id, self.apps_root / app_id)
            self._create_source(app_id)

    def _create_source(self, app_id):
        source_root = self.sources_root / app_id
        source_root.mkdir()
        if app_id == "dipdesk":
            shutil.copyfile(REPOSITORY_ROOT / "main/dipdesk.html", source_root / "index.html")
        else:
            shutil.copytree(
                REPOSITORY_ROOT / "docs" / app_id,
                source_root,
                dirs_exist_ok=True,
            )

    def _snapshot_apps(self):
        return {
            app_id: {
                path.relative_to(self.apps_root / app_id).as_posix(): path.read_bytes()
                for path in (self.apps_root / app_id).rglob("*") if path.is_file()
            }
            for app_id in refresh_sd_apps.APP_DEFINITIONS
        }

    def _read_catalog(self):
        return json.loads((self.apps_root / "manifest.json").read_text(encoding="utf-8"))

    def _write_catalog(self, catalog):
        (self.apps_root / "manifest.json").write_text(json.dumps(catalog), encoding="utf-8")

    def _clone_fixtures(self, git_url, destination):
        for app in self._read_catalog()["apps"]:
            if app["gitUrl"] == git_url:
                app_id = app["id"]
                shutil.copytree(self.sources_root / app_id, destination)
                (destination / "LICENSE").write_text("app license", encoding="utf-8")
                return
        self.fail(f"unexpected repository URL: {git_url}")

    def _refresh(self):
        with mock.patch.object(refresh_sd_apps, "_clone_repository", side_effect=self._clone_fixtures):
            return refresh_sd_apps.refresh_sd_apps(self.apps_root)

    def test_checked_in_catalog_lists_all_app_sources(self):
        catalog = json.loads((REPOSITORY_ROOT / "sdcard/companion/apps/manifest.json").read_text(encoding="utf-8"))

        self.assertEqual(catalog["format"], refresh_sd_apps.CATALOG_FORMAT)
        self.assertEqual(
            {app["id"]: app["gitUrl"] for app in catalog["apps"]},
            EXPECTED_APP_GIT_URLS,
        )

    def test_refreshes_all_apps_from_manifest_sources_and_preserves_metadata(self):
        (self.apps_root / "wiki/README.md").write_text("local package notes\n", encoding="utf-8")
        original_manifests = {
            app_id: json.loads((self.apps_root / app_id / "manifest.json").read_text(encoding="utf-8"))
            for app_id in refresh_sd_apps.APP_DEFINITIONS
        }

        refreshed = self._refresh()

        self.assertEqual(set(refreshed), set(refresh_sd_apps.APP_DEFINITIONS))
        for app_id, expected_manifest in original_manifests.items():
            with self.subTest(app_id=app_id):
                manifest = json.loads((self.apps_root / app_id / "manifest.json").read_text(encoding="utf-8"))
                self.assertEqual(manifest, expected_manifest)
                self.assertTrue((self.apps_root / app_id / "index.html").is_file())
        self.assertEqual(
            (self.apps_root / "wiki/README.md").read_text(encoding="utf-8"),
            "local package notes\n",
        )
        self.assertFalse(any(path.name == "LICENSE" for path in self.apps_root.rglob("LICENSE")))

    def test_refreshes_only_apps_listed_in_catalog(self):
        catalog = self._read_catalog()
        catalog["apps"] = catalog["apps"][:1]
        self._write_catalog(catalog)
        before = self._snapshot_apps()

        with mock.patch.object(refresh_sd_apps, "_clone_repository", side_effect=self._clone_fixtures) as clone:
            refreshed = refresh_sd_apps.refresh_sd_apps(self.apps_root)

        self.assertEqual(refreshed, ["wiki"])
        clone.assert_called_once_with(EXPECTED_APP_GIT_URLS["wiki"], mock.ANY)
        after = self._snapshot_apps()
        for app_id in set(refresh_sd_apps.APP_DEFINITIONS).difference({"wiki"}):
            self.assertEqual(after[app_id], before[app_id])

    def test_recreates_missing_package_using_catalog_source(self):
        shutil.rmtree(self.apps_root / "wiki")

        self._refresh()

        manifest = json.loads((self.apps_root / "wiki/manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["gitUrl"], EXPECTED_APP_GIT_URLS["wiki"])
        self.assertTrue((self.apps_root / "wiki/index.html").is_file())

    def test_missing_git_url_fails_without_modifying_existing_packages(self):
        catalog = self._read_catalog()
        del catalog["apps"][0]["gitUrl"]
        self._write_catalog(catalog)
        before = self._snapshot_apps()

        with mock.patch.object(refresh_sd_apps, "_clone_repository") as clone_repository:
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "gitUrl"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        clone_repository.assert_not_called()
        self.assertEqual(self._snapshot_apps(), before)

    def test_invalid_git_url_fails_without_modifying_existing_packages(self):
        catalog = self._read_catalog()
        catalog["apps"][0]["gitUrl"] = "file:///tmp/source"
        self._write_catalog(catalog)
        before = self._snapshot_apps()

        with mock.patch.object(refresh_sd_apps, "_clone_repository") as clone_repository:
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "HTTPS GitHub URL"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        clone_repository.assert_not_called()
        self.assertEqual(self._snapshot_apps(), before)

    def test_duplicate_catalog_ids_are_rejected_without_modifying_packages(self):
        catalog = self._read_catalog()
        catalog["apps"].append(dict(catalog["apps"][0]))
        self._write_catalog(catalog)
        before = self._snapshot_apps()

        with mock.patch.object(refresh_sd_apps, "_clone_repository") as clone_repository:
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "duplicate application ID"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        clone_repository.assert_not_called()
        self.assertEqual(self._snapshot_apps(), before)

    def test_unknown_catalog_ids_are_rejected_without_modifying_packages(self):
        catalog = self._read_catalog()
        catalog["apps"][0]["id"] = "unknown-app"
        self._write_catalog(catalog)
        before = self._snapshot_apps()

        with mock.patch.object(refresh_sd_apps, "_clone_repository") as clone_repository:
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "unknown application ID"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        clone_repository.assert_not_called()
        self.assertEqual(self._snapshot_apps(), before)

    def test_explicit_refresh_cannot_select_an_app_omitted_from_catalog(self):
        catalog = self._read_catalog()
        catalog["apps"] = catalog["apps"][:1]
        self._write_catalog(catalog)

        with mock.patch.object(refresh_sd_apps, "_clone_repository") as clone_repository:
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "not listed in the catalog"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root, ["ham-kb"])

        clone_repository.assert_not_called()

    def test_invalid_repository_content_keeps_all_existing_packages(self):
        before = self._snapshot_apps()

        def clone_invalid_electrical_source(git_url, destination):
            app_id = next(app["id"] for app in self._read_catalog()["apps"] if app["gitUrl"] == git_url)
            shutil.copytree(self.sources_root / app_id, destination)
            if app_id == "electrical-kb":
                (destination / "topics/catalog.json").unlink()

        with mock.patch.object(refresh_sd_apps, "_clone_repository", side_effect=clone_invalid_electrical_source):
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "Electrical KB"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        self.assertEqual(self._snapshot_apps(), before)

    def test_swap_failure_rolls_back_already_installed_packages(self):
        before = self._snapshot_apps()
        replace = Path.replace

        def fail_second_package(path, destination):
            if path.parent.name == "packages" and path.name == "electrical-kb":
                raise OSError("simulated package swap failure")
            return replace(path, destination)

        with (
            mock.patch.object(refresh_sd_apps, "_clone_repository", side_effect=self._clone_fixtures),
            mock.patch.object(Path, "replace", autospec=True, side_effect=fail_second_package),
        ):
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "simulated package swap failure"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        self.assertEqual(self._snapshot_apps(), before)

    def test_download_failure_keeps_all_existing_packages(self):
        before = self._snapshot_apps()

        with mock.patch.object(
            refresh_sd_apps,
            "_clone_repository",
            side_effect=refresh_sd_apps.RefreshError("simulated clone failure"),
        ):
            with self.assertRaisesRegex(refresh_sd_apps.RefreshError, "simulated clone failure"):
                refresh_sd_apps.refresh_sd_apps(self.apps_root)

        self.assertEqual(self._snapshot_apps(), before)


if __name__ == "__main__":
    unittest.main()