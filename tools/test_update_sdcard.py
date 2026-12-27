import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from urllib.error import HTTPError
from urllib.parse import parse_qs, urlsplit
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parent))
import update_sdcard


class UpdateSdCardTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)
        self.source = Path(self.temporary_directory.name) / "source"
        self.source.mkdir()

    def test_collects_nested_files_with_remote_prefix(self):
        (self.source / "root.bin").write_bytes(b"root")
        nested = self.source / "theme" / "night"
        nested.mkdir(parents=True)
        (nested / "index é.json").write_bytes(b"{}")

        files = update_sdcard.collect_upload_files(self.source, "companion/assets")

        self.assertEqual(
            [(item.remote_path, item.size) for item in files],
            [
                ("companion/assets/root.bin", 4),
                ("companion/assets/theme/night/index é.json", 2),
            ],
        )

    def test_rejects_oversized_file_before_network_access(self):
        oversized = self.source / "large.bin"
        with oversized.open("wb") as file:
            file.truncate(update_sdcard.MAX_FILE_SIZE + 1)

        with self.assertRaisesRegex(ValueError, "8 MiB"):
            update_sdcard.collect_upload_files(self.source)

    def test_rejects_invalid_remote_paths(self):
        with self.assertRaisesRegex(ValueError, "traversal"):
            update_sdcard.validate_sd_path("assets/../config.ini")
        with self.assertRaisesRegex(ValueError, "126"):
            update_sdcard.validate_sd_path("a" * 127)
        with self.assertRaisesRegex(ValueError, "reserved"):
            update_sdcard.validate_sd_path("DTAP1234.TMP")

    def test_rejects_symbolic_links(self):
        external = Path(self.temporary_directory.name) / "outside.bin"
        external.write_bytes(b"outside")
        (self.source / "linked.bin").symlink_to(external)

        with self.assertRaisesRegex(ValueError, "symbolic links"):
            update_sdcard.collect_upload_files(self.source)

    def test_logs_in_uploads_raw_bytes_and_logs_out(self):
        local_file = self.source / "theme" / "index é.json"
        local_file.parent.mkdir()
        local_file.write_bytes(b'{"ok":true}\x00')
        files = update_sdcard.collect_upload_files(self.source, "companion")
        responses = [
            io.BytesIO(json.dumps({"token": "test-token"}).encode()),
            io.BytesIO(json.dumps({"path": "companion", "entries": [], "next_offset": 0, "complete": True}).encode()),
            io.BytesIO(json.dumps({"path": "companion/theme", "entries": [], "next_offset": 0, "complete": True}).encode()),
            io.BytesIO(json.dumps({"ok": True, "bytes": 12}).encode()),
            io.BytesIO(b"{}"),
        ]
        updater = update_sdcard.SDCardUpdater("http://device.local")

        with patch.object(update_sdcard, "urlopen", side_effect=responses) as urlopen:
            total_bytes = updater.update_files(files, "operator", "secret")

        self.assertEqual(total_bytes, 12)
        login_request = urlopen.call_args_list[0].args[0]
        listing_request = urlopen.call_args_list[2].args[0]
        upload_request = urlopen.call_args_list[3].args[0]
        logout_request = urlopen.call_args_list[4].args[0]
        self.assertEqual(login_request.get_method(), "POST")
        self.assertEqual(json.loads(login_request.data), {"username": "operator", "password": "secret"})
        self.assertEqual(listing_request.get_method(), "GET")
        self.assertEqual(listing_request.get_header("Authorization"), "Bearer test-token")
        self.assertEqual(
            parse_qs(urlsplit(listing_request.full_url).query),
            {"path": ["companion/theme"], "offset": ["0"]},
        )
        self.assertEqual(upload_request.data, b'{"ok":true}\x00')
        self.assertEqual(upload_request.get_header("Content-type"), "application/octet-stream")
        self.assertEqual(upload_request.get_header("Authorization"), "Bearer test-token")
        query = parse_qs(urlsplit(upload_request.full_url).query)
        self.assertEqual(query, {"path": ["companion/theme/index é.json"], "overwrite": ["true"]})
        self.assertEqual(logout_request.full_url, "http://device.local/api/v1/auth/logout")

    def test_requires_device_confirmation_of_full_upload(self):
        local_file = self.source / "file.bin"
        local_file.write_bytes(b"data")
        files = update_sdcard.collect_upload_files(self.source)
        responses = [
            io.BytesIO(json.dumps({"token": "test-token"}).encode()),
            io.BytesIO(json.dumps({"ok": True, "bytes": 3}).encode()),
            io.BytesIO(b"{}"),
        ]
        updater = update_sdcard.SDCardUpdater("http://device.local")

        with patch.object(update_sdcard, "urlopen", side_effect=responses):
            with self.assertRaisesRegex(update_sdcard.SDCardUpdateError, "complete upload"):
                updater.update_files(files, "operator", "secret")

    def test_creates_missing_destination_directories_parent_first(self):
        local_file = self.source / "nested" / "deeper" / "file.bin"
        local_file.parent.mkdir(parents=True)
        local_file.write_bytes(b"data")
        files = update_sdcard.collect_upload_files(self.source)
        updater = update_sdcard.SDCardUpdater("http://device.local")
        missing_directory = update_sdcard.SDCardUpdateError(
            "HTTP 404 for /api/v1/sd/files"
        )

        with patch.object(
            updater,
            "list_directory",
            side_effect=[missing_directory, None, missing_directory, None],
        ) as list_directory:
            with patch.object(updater, "create_directory", create=True) as create_directory:
                updater.verify_destination_directories("test-token", files)

        self.assertEqual(
            [call.args[1] for call in list_directory.call_args_list],
            ["nested", "nested", "nested/deeper", "nested/deeper"],
        )
        self.assertEqual(
            [call.args[1] for call in create_directory.call_args_list],
            ["nested", "nested/deeper"],
        )

    def test_create_directory_uses_authenticated_api(self):
        response = io.BytesIO(json.dumps({"ok": True, "path": "nested/deeper"}).encode())
        updater = update_sdcard.SDCardUpdater("http://device.local")

        with patch.object(update_sdcard, "urlopen", return_value=response) as urlopen:
            updater.create_directory("test-token", "nested/deeper")

        request = urlopen.call_args.args[0]
        self.assertEqual(request.get_method(), "POST")
        self.assertEqual(request.get_header("Authorization"), "Bearer test-token")
        self.assertEqual(
            parse_qs(urlsplit(request.full_url).query),
            {"path": ["nested/deeper"]},
        )

    def test_uses_password_environment_variable_without_prompting(self):
        with patch.dict("os.environ", {"DIPSTICK_PASSWORD": "dipstick"}):
            self.assertEqual(update_sdcard.get_webgui_password("dipstick"), "dipstick")

    def test_uses_default_password_without_prompting(self):
        with patch.dict("os.environ", {}, clear=True):
            self.assertEqual(update_sdcard.get_webgui_password("dipstick"), "dipstick")

    def test_retries_directory_listing_after_busy_response(self):
        busy_response = HTTPError(
            "http://device.local/api/v1/sd/files",
            503,
            "Service Unavailable",
            {},
            io.BytesIO(b'{"error":"another NanoVNA operation is in progress"}'),
        )
        listing = io.BytesIO(json.dumps({
            "path": "companion/apps",
            "entries": [],
            "next_offset": 0,
            "complete": True,
        }).encode())
        updater = update_sdcard.SDCardUpdater("http://device.local")

        with patch.object(update_sdcard, "urlopen", side_effect=[busy_response, listing]) as urlopen:
            with patch.object(update_sdcard.time, "sleep") as sleep:
                updater.list_directory("test-token", "companion/apps")

        self.assertEqual(urlopen.call_count, 2)
        sleep.assert_called_once_with(2)


if __name__ == "__main__":
    unittest.main()