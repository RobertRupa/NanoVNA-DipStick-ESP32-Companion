import json
from pathlib import Path
import re
import shutil
import tempfile
import threading
import unittest
from urllib.error import HTTPError
from urllib.parse import quote
from urllib.request import Request, urlopen
from unittest.mock import patch

from tools.build_webgui import build_webgui
from tools.dtapi_server.webgui_test import DTAPIRequestError, WebGUITestHTTPServer


class DTAPIWebGUITestBridgeTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)
        self.root = Path(self.temporary_directory.name) / "sdcard"
        self.root.mkdir()
        (self.root / "seed.bin").write_bytes(b"seed\x00data")
        (self.root / "folder").mkdir()
        self.server = WebGUITestHTTPServer(("127.0.0.1", 0), self.root)
        self.server_thread = threading.Thread(
            target=self.server.serve_forever,
            daemon=True,
        )
        self.server_thread.start()
        self.addCleanup(self._close_server)
        self.base_url = f"http://127.0.0.1:{self.server.server_port}"

    def _close_server(self):
        self.server.shutdown()
        self.server.server_close()
        self.server_thread.join(timeout=2)

    def request(self, method, path, body=None, headers=None, status=200):
        request = Request(
            self.base_url + path,
            data=body,
            headers=headers or {},
            method=method,
        )
        try:
            response = urlopen(request, timeout=5)
        except HTTPError as error:
            response = error
        body = response.read()
        headers = response.headers
        response.close()
        if response.status != status:
            self.fail(f"Expected HTTP {status}, got {response.status}: {body!r}")
        return body, headers

    def login(self):
        response, _ = self.request(
            "POST",
            "/api/v1/auth/login",
            json.dumps({
                "username": "dipstick",
                "password": "dipstick",
            }).encode("utf-8"),
            {"Content-Type": "application/json"},
        )
        return json.loads(response)["token"]

    def test_authenticated_webgui_serves_real_page_and_reads_dtapi_files(self):
        page, headers = self.request("GET", "/")
        self.assertIn(b"NanoVNA-H4 SD card files", page)
        self.assertIn(b"assetCacheRefresh", page)
        self.assertIn(b"dipstick-companion-assets-v1", page)
        self.assertTrue(headers.get_content_type().startswith("text/html"))

        self.request("GET", "/api/v1/sd/files", status=401)
        token = self.login()
        auth = {"Authorization": f"Bearer {token}"}
        listing, _ = self.request("GET", "/api/v1/sd/files?path=&offset=0", headers=auth)
        entries = json.loads(listing)["entries"]
        self.assertEqual(
            [(entry["name"], entry["directory"]) for entry in entries],
            [("folder", True), ("seed.bin", False)],
        )
        downloaded, download_headers = self.request(
            "GET", "/api/v1/sd/file?path=seed.bin", headers=auth
        )
        self.assertEqual(downloaded, b"seed\x00data")
        self.assertEqual(download_headers.get_content_type(), "application/octet-stream")

    def test_authenticated_theme_assets_use_existing_sd_file_route(self):
        repository_sd = Path(__file__).resolve().parents[1] / "sdcard"
        asset_directories = (
            "companion/theme/dipstick",
            "companion/fonts",
            "dipstick/fonts",
        )
        for directory in asset_directories:
            shutil.copytree(
                repository_sd / directory,
                self.root / directory,
                dirs_exist_ok=True,
            )

        theme_index_path = "companion/theme/dipstick/index.json"
        font_index_path = "companion/fonts/fonts.json"
        theme_index = json.loads((self.root / theme_index_path).read_text(encoding="utf-8"))
        font_index = json.loads((self.root / font_index_path).read_text(encoding="utf-8"))
        self.assertEqual(len(theme_index["themes"]), 5)
        self.assertEqual(len(font_index["variants"]), 2)

        asset_paths = [theme_index_path, font_index_path]
        for theme in theme_index["themes"]:
            theme_root = f"companion/theme/dipstick/{theme['directory']}"
            asset_paths.extend(
                f"{theme_root}/{name}"
                for name in (
                    "theme.css",
                    "theme.json",
                    "design-tokens.json",
                    "layout.json",
                    "screens.json",
                    "controls.json",
                )
            )
        for variant in font_index["variants"]:
            font_root = Path("companion/fonts") / variant["directory"]
            font_set_path = str(font_root / "fonts.json")
            asset_paths.append(font_set_path)
            font_set = json.loads((self.root / font_set_path).read_text(encoding="utf-8"))
            for font in font_set["fonts"]:
                asset_paths.extend(
                    str(font_root / filename)
                    for filename in (font["metadata"], font["atlas"])
                )
        asset_paths.extend(
            f"dipstick/fonts/{name}"
            for name in ("BIG.FNT", "BODYB.FNT", "HUGE.FNT", "TITLE.FNT")
        )

        self.request(
            "GET", f"/api/v1/sd/file?path={quote(theme_index_path, safe='')}",
            status=401,
        )
        token = self.login()
        auth = {"Authorization": f"Bearer {token}"}
        for path in asset_paths:
            downloaded, headers = self.request(
                "GET", f"/api/v1/sd/file?path={quote(path, safe='')}", headers=auth,
            )
            self.assertEqual(downloaded, (self.root / path).read_bytes(), path)
            self.assertEqual(headers.get_content_type(), "application/octet-stream")

        missing_path = "companion/theme/dipstick/missing.json"
        self.request(
            "GET", f"/api/v1/sd/file?path={quote(missing_path, safe='')}",
            headers=auth, status=404,
        )
        invalid_index = self.root / theme_index_path
        invalid_index.write_text("{invalid JSON", encoding="utf-8")
        invalid_response, _ = self.request(
            "GET", f"/api/v1/sd/file?path={quote(theme_index_path, safe='')}",
            headers=auth,
        )
        self.assertEqual(invalid_response, b"{invalid JSON")
        with patch.object(
            self.server.peer.client,
            "download_file",
            side_effect=DTAPIRequestError(504, "Simulated DTAPI transfer timeout"),
        ):
            self.request(
                "GET", f"/api/v1/sd/file?path={quote(theme_index_path, safe='')}",
                headers=auth, status=504,
            )

        page, _ = self.request("GET", "/")
        self.assertIn(b'id="assetLoader"', page)
        self.assertIn(b"function loadCompanionAssets()", page)
        self.assertIn(b"sdAssetCache", page)
        self.assertIn(b"applyEmbeddedThemeFallback", page)
        self.assertIn(b"Unsupported or invalid DipStick theme index.", page)
        self.assertIn(b"Retry SD resource loading", page)
        self.assertIn(b"function renderCompanionNavigation(screenRoles)", page)
        self.assertIn(b"function showCompanionView(viewId)", page)
        self.assertIn(b"async function applyBitmapTypography(root = document)", page)
        self.assertIn(b"dipstick-companion-screen-roles-v2", page)
        self.assertNotIn(b"lcdWorkspace", page)
        self.assertNotIn(b"lcdScreenCanvas", page)
        self.assertNotIn(b"handleLcdDisplayClick", page)
        self.assertIn(b"/api/v1/sd/file?path=", page)
        self.assertIn(b"max-width: 760px", page)
        self.assertNotIn(b"/api/v1/lcd/assets", page)

    def test_sd_routes_wait_for_an_in_progress_h4_operation(self):
        web_server = (Path(__file__).resolve().parents[1] / "main" / "web_server.c").read_text(
            encoding="utf-8"
        )
        for route_name in (
            "async_sd_list_route",
            "async_sd_download_route",
            "async_sd_upload_route",
            "async_sd_delete_route",
            "async_sd_mkdir_route",
        ):
            with self.subTest(route=route_name):
                route = re.search(
                    rf"static h4_async_route_t {route_name} = \{{(.*?)\n  \}};",
                    web_server,
                    re.DOTALL,
                )
                self.assertIsNotNone(route, f"Missing route declaration: {route_name}")
                self.assertRegex(route.group(1), r"\.lock_wait_ms\s*=\s*H4_SD_LOCK_WAIT_MS")
        repository_root = Path(__file__).resolve().parents[1]
        webgui = build_webgui(
            repository_root / "main" / "webgui.html",
            repository_root / "main" / "webgui",
        )
        self.assertRegex(
            webgui,
            r"const SD_ASSET_TIMEOUT_MS = SD_FILE_TIMEOUT_MS \+ 180000;",
        )
        self.assertIn("{}, true, SD_ASSET_TIMEOUT_MS);", webgui)

    def test_theme_runtime_applies_design_tokens_globally(self):
        repository_root = Path(__file__).resolve().parents[1]
        webgui = build_webgui(
            repository_root / "main" / "webgui.html",
            repository_root / "main" / "webgui",
        )

        self.assertIn("function validateThemeStylesheet(css)", webgui)
        self.assertIn("function validateThemeDesignTokens(data, themeId)", webgui)
        self.assertIn("async function applySdTheme(theme)", webgui)
        self.assertIn("document.documentElement.dataset.designTheme = theme.id", webgui)
        self.assertIn("setProperty('--content-max-width'", webgui)
        self.assertIn("setProperty('--font-family-body'", webgui)
        self.assertNotIn("sdLcdThemeStyle", webgui)
        self.assertNotIn("lcdScreenCanvas", webgui)

    def test_sd_app_catalog_resources_and_guest_boundaries(self):
        apps_root = self.root / "companion" / "apps"
        public_root = apps_root / "public-tool"
        private_root = apps_root / "private-tool"
        invalid_root = apps_root / "broken-tool"
        for app_root in (public_root, private_root, invalid_root):
            app_root.mkdir(parents=True)

        public_manifest = {
            "format": "dipstick-app-v1",
            "name": "Public Tool",
            "version": "1.0.0",
            "description": "A public SD application",
            "thumbnail": "images/preview.png",
            "requiresLogin": False,
            "entry": "index.html",
            "gitUrl": "https://example.test/public-tool",
        }
        private_manifest = {
            "format": "dipstick-app-v1",
            "name": "Private Tool",
            "version": "2.0",
            "description": "A protected SD application",
            "thumbnail": "thumbnail.svg",
            "requiresLogin": True,
            "entry": "app/index.html",
        }
        repository_apps = Path(__file__).resolve().parents[1] / "sdcard" / "companion" / "apps"
        wiki_root = apps_root / "wiki"
        dipdesk_root = apps_root / "dipdesk"
        shutil.copytree(repository_apps / "wiki", wiki_root)
        shutil.copytree(repository_apps / "dipdesk", dipdesk_root)
        missing_entry_root = apps_root / "missing-entry"
        missing_entry_root.mkdir()
        (missing_entry_root / "manifest.json").write_text(json.dumps({
            "format": "dipstick-app-v1",
            "name": "Missing Entry",
            "version": "1.0",
            "description": "A package with a missing entry resource",
            "thumbnail": "thumbnail.svg",
            "requiresLogin": False,
            "entry": "index.html",
        }), encoding="utf-8")
        (missing_entry_root / "thumbnail.svg").write_text("<svg/>", encoding="utf-8")
        (public_root / "manifest.json").write_text(json.dumps(public_manifest), encoding="utf-8")
        (public_root / "index.html").write_text(
            '<link rel="stylesheet" href="style.css"><script src="app.js"></script>',
            encoding="utf-8",
        )
        (public_root / "style.css").write_text("body { color: teal; }", encoding="utf-8")
        (public_root / "app.js").write_text("window.ready = true;", encoding="utf-8")
        (public_root / "images").mkdir()
        (public_root / "images" / "preview.png").write_bytes(b"png-preview")
        (private_root / "manifest.json").write_text(json.dumps(private_manifest), encoding="utf-8")
        (private_root / "thumbnail.svg").write_text("<svg/>", encoding="utf-8")
        (private_root / "app").mkdir()
        (private_root / "app" / "index.html").write_text("private app", encoding="utf-8")
        (invalid_root / "manifest.json").write_text(
            json.dumps({"format": "dipstick-app-v1", "name": "Incomplete"}),
            encoding="utf-8",
        )
        (apps_root / "manifest.json").write_text(json.dumps({
            "format": "dipstick-app-catalog-v1",
            "apps": [
                {"id": "wiki", "gitUrl": "https://github.com/RobertRupa/NanoVNA-DipStick-Wiki"},
                {"id": "public-tool", "gitUrl": "https://github.com/example/public-tool"},
                {"id": "private-tool", "gitUrl": "https://github.com/example/private-tool"},
                {"id": "missing-entry", "gitUrl": "https://github.com/example/missing-entry"},
                {"id": "not-installed", "gitUrl": "https://github.com/example/not-installed"},
            ],
        }), encoding="utf-8")

        catalog, _ = self.request("GET", "/api/v1/apps")
        public_apps = json.loads(catalog)["apps"]
        public_ids = {app["id"] for app in public_apps}
        self.assertEqual(public_ids, {"wiki", "missing-entry", "public-tool"})
        public_tool = next(app for app in public_apps if app["id"] == "public-tool")
        self.assertEqual(public_tool["gitUrl"], public_manifest["gitUrl"])
        self.assertNotIn(b"token", catalog)

        wiki_entry, wiki_entry_headers = self.request(
            "GET", "/api/v1/app-resources/wiki/index.html",
            headers={"Origin": "null"},
        )
        self.assertIn(b"theme/default.css", wiki_entry)
        self.assertNotIn(b"/wiki/", wiki_entry)
        self.assertEqual(wiki_entry_headers.get_content_type(), "text/html")
        self.assertEqual(wiki_entry_headers.get("Access-Control-Allow-Origin"), "*")
        resource_source = (Path(__file__).resolve().parents[1] / "main" / "sd_file_transfer.c").read_text(
            encoding="utf-8"
        )
        resource_handler = re.search(
            r"esp_err_t sd_app_resource_handler\(.*?(?=\nesp_err_t sd_file_download_handler)",
            resource_source,
            re.DOTALL,
        )
        self.assertIsNotNone(resource_handler)
        self.assertIn('"Access-Control-Allow-Origin", "*"', resource_handler.group())
        wiki_css, wiki_css_headers = self.request(
            "GET", "/api/v1/app-resources/wiki/theme/default.css"
        )
        self.assertTrue(wiki_css)
        self.assertEqual(wiki_css_headers.get_content_type(), "text/css")
        wiki_script, wiki_script_headers = self.request(
            "GET", "/api/v1/app-resources/wiki/assets/js/wiki.js"
        )
        self.assertIn(b"new URL(\"../../\"", wiki_script)
        self.assertEqual(wiki_script_headers.get_content_type(), "application/javascript")
        wiki_catalog, wiki_catalog_headers = self.request(
            "GET", "/api/v1/app-resources/wiki/topics/catalog.json",
            headers={"Origin": "null"},
        )
        self.assertIn(b"topics", wiki_catalog)
        self.assertEqual(wiki_catalog_headers.get_content_type(), "application/json")
        wiki_thumbnail, wiki_thumbnail_headers = self.request(
            "GET", "/api/v1/app-resources/wiki/thumbnail.svg"
        )
        self.assertIn(b">Wiki<", wiki_thumbnail)
        self.assertEqual(wiki_thumbnail_headers.get_content_type(), "image/svg+xml")

        html, html_headers = self.request(
            "GET", "/api/v1/app-resources/public-tool/index.html"
        )
        self.assertIn(b"style.css", html)
        self.assertEqual(html_headers.get_content_type(), "text/html")
        css, css_headers = self.request(
            "GET", "/api/v1/app-resources/public-tool/style.css"
        )
        self.assertEqual(css, b"body { color: teal; }")
        self.assertEqual(css_headers.get_content_type(), "text/css")
        script, script_headers = self.request(
            "GET", "/api/v1/app-resources/public-tool/app.js"
        )
        self.assertIn(b"window.ready", script)
        self.assertEqual(script_headers.get_content_type(), "application/javascript")
        image, image_headers = self.request(
            "GET", "/api/v1/app-resources/public-tool/images/preview.png"
        )
        self.assertEqual(image, b"png-preview")
        self.assertEqual(image_headers.get_content_type(), "image/png")

        self.request(
            "GET", "/api/v1/app-resources/private-tool/app/index.html", status=401
        )
        private_access = json.dumps({"appId": "private-tool"}).encode("utf-8")
        self.request(
            "POST", "/api/v1/apps/access", private_access,
            {"Content-Type": "application/json"}, status=401,
        )
        self.request(
            "GET", "/api/v1/app-resources/public-tool/%2e%2e%2fseed.bin", status=400
        )
        self.request(
            "GET", "/api/v1/app-resources/public-tool/unknown.txt", status=415
        )
        self.request(
            "GET", "/api/v1/app-resources/missing-entry/index.html", status=404
        )
        fallback_wiki, _ = self.request("GET", "/wiki/")
        self.assertEqual(fallback_wiki, (Path(__file__).resolve().parents[1] / "docs/wiki/index.html").read_bytes())
        self.request("GET", "/dipdesk", status=404)
        self.assertIn(b'href="/wiki"', self.server.webgui_html)
        self.assertNotIn(b'href="/dipdesk"', self.server.webgui_html)
        self.assertIn(b'href="#sdAppCatalog"', self.server.webgui_html)
        self.assertIn(b"sdAppEmbeddedFallback", self.server.webgui_html)

        repository_root = Path(__file__).resolve().parents[1]
        web_server = (repository_root / "main" / "web_server.c").read_text(encoding="utf-8")
        cmake = (repository_root / "main" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertNotIn("dipdesk_html_start", web_server)
        self.assertNotIn('"/dipdesk*"', web_server)
        self.assertNotIn('"${CMAKE_CURRENT_LIST_DIR}/dipdesk.html"', cmake)

        token = self.login()
        auth = {"Authorization": f"Bearer {token}"}
        grant_body = json.dumps({"appId": "private-tool"}).encode("utf-8")
        grant_response, _ = self.request(
            "POST", "/api/v1/apps/access", grant_body,
            {**auth, "Content-Type": "application/json"},
        )
        capability = json.loads(grant_response)["capability"]
        self.assertRegex(capability, r"^[0-9a-f]{32}$")
        authenticated_catalog, _ = self.request("GET", "/api/v1/apps", headers=auth)
        self.assertEqual(
            sorted(app["id"] for app in json.loads(authenticated_catalog)["apps"]),
            ["missing-entry", "private-tool", "public-tool", "wiki"],
        )
        private_page, private_headers = self.request(
            "GET",
            f"/api/v1/app-access/{capability}/private-tool/app/index.html",
        )
        self.assertEqual(private_page, b"private app")
        self.assertEqual(private_headers.get_content_type(), "text/html")
        self.assertEqual(private_headers.get("Access-Control-Allow-Origin"), "*")
        self.assertIsNone(private_headers.get("Access-Control-Allow-Credentials"))
        self.request(
            "GET", f"/api/v1/app-access/{capability}/public-tool/index.html", status=401
        )
        dipdesk_grant_body = json.dumps({"appId": "dipdesk"}).encode("utf-8")
        dipdesk_grant, _ = self.request(
            "POST", "/api/v1/apps/access", dipdesk_grant_body,
            {**auth, "Content-Type": "application/json"},
        )
        dipdesk_capability = json.loads(dipdesk_grant)["capability"]
        dipdesk_page, dipdesk_headers = self.request(
            "GET", f"/api/v1/app-access/{dipdesk_capability}/dipdesk/index.html"
        )
        self.assertEqual(dipdesk_page, (dipdesk_root / "index.html").read_bytes())
        self.assertEqual(dipdesk_headers.get_content_type(), "text/html")
        self.assertNotIn(b"allow-same-origin", self.server.webgui_html)
        self.assertIn(b'sandbox="allow-scripts"', self.server.webgui_html)
        self.assertIn(b"event.origin !== 'null'", self.server.webgui_html)
        self.assertIn(b"Unsupported host operation.", self.server.webgui_html)
        self.assertIn(
            b"sdApplications = sdApplications.filter(app => !app.requiresLogin)",
            self.server.webgui_html,
        )

    def test_sd_app_catalog_rejects_malformed_central_manifest(self):
        apps_root = self.root / "companion" / "apps"
        apps_root.mkdir(parents=True)
        (apps_root / "manifest.json").write_text(json.dumps({
            "format": "unsupported-catalog",
            "apps": [],
        }), encoding="utf-8")

        self.request("GET", "/api/v1/apps", status=502)

    def test_embedded_wiki_fallback_and_sd_only_dipdesk_without_sd_apps(self):
        catalog, _ = self.request("GET", "/api/v1/apps")
        self.assertEqual(json.loads(catalog)["apps"], [])
        self.assertIn(b"toggle('hidden', !authToken || !dipdeskApp)", self.server.webgui_html)
        wiki, wiki_headers = self.request("GET", "/wiki")
        self.assertEqual(wiki, (Path(__file__).resolve().parents[1] / "docs/wiki/index.html").read_bytes())
        self.assertEqual(wiki_headers.get_content_type(), "text/html")
        self.request("GET", "/dipdesk", status=404)

    def test_dtapi_upload_overwrite_delete_and_negative_responses(self):
        token = self.login()
        auth = {"Authorization": f"Bearer {token}"}
        directory_path = "/api/v1/sd/directory?path=folder%2Fcreated"
        self.request("POST", directory_path, status=401)
        created, _ = self.request("POST", directory_path, headers=auth)
        self.assertEqual(json.loads(created), {"ok": True, "path": "folder/created"})
        self.request("POST", directory_path, headers=auth)
        self.assertTrue((self.root / "folder" / "created").is_dir())
        self.request(
            "POST", "/api/v1/sd/directory?path=missing%2Fchild", headers=auth,
            status=404,
        )
        self.request(
            "POST", "/api/v1/sd/directory?path=..%2Foutside", headers=auth,
            status=400,
        )
        body = bytes(range(256)) + b"\x00tail"
        path = "/api/v1/sd/file?path=uploaded.bin"
        result, _ = self.request(
            "POST", path, body,
            {**auth, "Content-Type": "application/octet-stream"},
            status=201,
        )
        self.assertEqual(json.loads(result)["bytes"], len(body))
        self.request(
            "POST", path, b"duplicate",
            {**auth, "Content-Type": "application/octet-stream"},
            status=409,
        )
        self.request(
            "POST", path + "&overwrite=true", b"replaced",
            {**auth, "Content-Type": "application/octet-stream"},
        )
        replaced, _ = self.request(
            "GET", path, headers=auth,
        )
        self.assertEqual(replaced, b"replaced")

        self.request(
            "DELETE", path, headers=auth, status=400,
        )
        self.request(
            "DELETE", path + "&confirm=true", headers=auth,
        )
        self.request(
            "GET", path, headers=auth, status=404,
        )
        self.request(
            "DELETE", "/api/v1/sd/file?path=folder&confirm=true",
            headers=auth, status=409,
        )
        self.request(
            "GET", "/api/v1/sd/files?path=..%2F..%2FREADME.md",
            headers=auth, status=400,
        )
        self.assertTrue((self.root / "folder").is_dir())


if __name__ == "__main__":
    unittest.main()