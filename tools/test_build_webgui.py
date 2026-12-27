from pathlib import Path
import tempfile
import unittest

from tools.build_webgui import (
    BODY_MODULES,
    SCRIPT_MODULES,
    STYLE_MODULES,
    WebGUIBuildError,
    build_webgui,
)


class WebGUIBuildTest(unittest.TestCase):
    def setUp(self):
        self.temporary_directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary_directory.cleanup)
        self.root = Path(self.temporary_directory.name)
        self.source_root = self.root / "webgui"
        self.template = self.root / "webgui.html"
        self.template.write_text(
            "<!doctype html>\n"
            "<html><head><style>{{WEBGUI_STYLES}}</style></head>"
            "<body>{{WEBGUI_BODY}}<script>{{WEBGUI_SCRIPTS}}</script></body></html>\n",
            encoding="utf-8",
        )
        modules = (
            *STYLE_MODULES,
            *BODY_MODULES,
            *SCRIPT_MODULES,
        )
        for index, module in enumerate(modules):
            path = self.source_root / module
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"module-{index}\n", encoding="utf-8")

    def build(self, **kwargs):
        return build_webgui(self.template, self.source_root, **kwargs)

    def test_build_uses_declared_module_order(self):
        document = self.build()
        ordered_markers = [
            f"module-{index}"
            for index in range(len(STYLE_MODULES) + len(BODY_MODULES) + len(SCRIPT_MODULES))
        ]
        positions = [document.index(marker) for marker in ordered_markers]
        self.assertEqual(positions, sorted(positions))

    def test_build_output_is_deterministic(self):
        self.assertEqual(self.build(), self.build())

    def test_missing_source_module_fails_with_path(self):
        missing_module = self.source_root / SCRIPT_MODULES[-1]
        missing_module.unlink()
        with self.assertRaisesRegex(WebGUIBuildError, SCRIPT_MODULES[-1]):
            self.build()

    def test_duplicate_module_fails(self):
        with self.assertRaisesRegex(WebGUIBuildError, "duplicate WebGUI module"):
            self.build(style_modules=(STYLE_MODULES[0], STYLE_MODULES[0]))

    def test_output_is_complete_and_has_no_external_runtime_assets(self):
        document = self.build()
        self.assertEqual(document.count("<html"), 1)
        self.assertEqual(document.count("<head"), 1)
        self.assertEqual(document.count("<body"), 1)
        self.assertEqual(document.count("<style>"), 1)
        self.assertEqual(document.count("<script>"), 1)
        self.assertNotIn("<script src=", document)
        self.assertNotIn("<link href=", document)
        self.assertNotIn("{{WEBGUI_", document)

    def test_sd_file_busy_dialog_is_included_in_the_shell(self):
        shell = (Path(__file__).parents[1] / "main" / "webgui" / "components" / "shell.html").read_text(
            encoding="utf-8"
        )
        self.assertIn('id="sdFilesBusyDialog"', shell)
        self.assertIn('aria-describedby="sdFilesBusyMessage"', shell)
        self.assertIn('<progress aria-label="SD card file operation in progress">', shell)

    def test_sd_asset_download_has_a_full_screen_overlay(self):
        repository_root = Path(__file__).parents[1]
        shell = (repository_root / "main" / "webgui" / "components" / "shell.html").read_text(
            encoding="utf-8"
        )
        styles = (repository_root / "main" / "webgui" / "styles" / "components.css").read_text(
            encoding="utf-8"
        )
        self.assertIn('id="assetLoader"', shell)
        self.assertIn('class="asset-loader-panel card"', shell)
        self.assertIn('.asset-loader[data-sd-fetch="true"]', styles)
        self.assertIn('position: fixed', styles)
        self.assertIn('z-index: 10002', styles)

    def test_sd_app_window_controls_are_bundled_and_keep_the_sandbox(self):
        repository_root = Path(__file__).parents[1]
        document = build_webgui(
            repository_root / "main" / "webgui.html",
            repository_root / "main" / "webgui",
        )
        self.assertIn('id="sdAppOpenNewTab"', document)
        self.assertIn('id="sdAppFullscreen"', document)
        self.assertIn('sandbox="allow-scripts"', document)
        self.assertIn("launchNewTab.textContent = 'Open in new tab'", document)
        self.assertIn("function openSdAppInNewTab(appId", document)
        self.assertIn("requestedSdAppIdFromLocation()", document)
        self.assertIn("clearSdAppLaunchRequest()", document)
        self.assertIn("#sdAppRuntime:fullscreen", document)

    def test_application_catalog_and_shortcuts_live_in_the_sidebar(self):
        repository_root = Path(__file__).parents[1]
        shell = (repository_root / "main" / "webgui" / "components" / "shell.html").read_text(
            encoding="utf-8"
        )
        sidebar = shell.split('<aside id="sdAppSidebar"', 1)[1].split("</aside>", 1)[0]
        self.assertIn('id="sdAppSidebarToggle"', shell)
        self.assertIn('aria-controls="sdAppSidebar"', shell)
        self.assertIn('id="sdAppCatalog"', sidebar)
        self.assertIn('id="wikiShortcut"', sidebar)
        self.assertIn('id="dipdeskShortcut"', sidebar)
        self.assertNotIn('id="sdAppCatalog"', shell.split('<aside id="sdAppSidebar"', 1)[0])
        document = build_webgui(
            repository_root / "main" / "webgui.html",
            repository_root / "main" / "webgui",
        )
        self.assertIn("function createSdAppSidebar", document)
        self.assertIn("aria-hidden", document)

    def test_wiki_shortcut_uses_wiki_app_id_and_keeps_firmware_fallback(self):
        repository_root = Path(__file__).parents[1]
        document = build_webgui(
            repository_root / "main" / "webgui.html",
            repository_root / "main" / "webgui",
        )
        self.assertIn("app.id === 'wiki'", document)
        self.assertIn("item.id === 'wiki'", document)
        self.assertIn("fallbackPages = {wiki: ['/wiki', 'Wiki']}", document)
        self.assertIn('id="wikiShortcut" class="wiki-link" href="/wiki">Wiki</a>', document)
        self.assertIn('id="wikiEmbeddedFallback" href="/wiki">Wiki</a>', document)
        self.assertNotIn("complete-wiki", document)
        self.assertNotIn("Complete Wiki", document)


if __name__ == "__main__":
    unittest.main()