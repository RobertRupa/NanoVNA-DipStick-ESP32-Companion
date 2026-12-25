import io
import sys
import unittest
import urllib.error
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parent))
import sync_h4_themes


THEME_SOURCE = """
const dt_theme_t dt_themes[2] = {
  { "DT",
    DT_RGB(0,0,0), DT_RGB(1,2,3), DT_RGB(4,5,6), DT_RGB(7,8,9),
    DT_RGB(10,11,12), DT_RGB(13,14,15), DT_RGB(16,17,18), DT_RGB(19,20,21),
    DT_RGB(22,23,24), DT_RGB(25,26,27), DT_RGB(28,29,30), DT_RGB(31,32,33),
    DT_RGB(34,35,36), DT_RGB(37,38,39), DT_RGB(40,41,42), DT_RGB(43,44,45) },
  { "DAY",
    DT_RGB(255,255,255), DT_RGB(1,2,3), DT_RGB(4,5,6), DT_RGB(7,8,9),
    DT_RGB(10,11,12), DT_RGB(13,14,15), DT_RGB(16,17,18), DT_RGB(19,20,21),
    DT_RGB(22,23,24), DT_RGB(25,26,27), DT_RGB(28,29,30), DT_RGB(31,32,33),
    DT_RGB(34,35,36), DT_RGB(37,38,39), DT_RGB(40,41,42), DT_RGB(43,44,45) },
};
"""


class SyncH4ThemesTest(unittest.TestCase):
    def test_local_fallback_snapshot_has_all_theme_colors(self):
        themes = sync_h4_themes.parse_fallback_themes(
            sync_h4_themes.FALLBACK_THEMES_PATH
        )

        self.assertEqual(
            [theme["name"] for theme in themes],
            ["DT", "NIGHT", "DAY", "PHOSPHOR", "CB SAFE"],
        )
        self.assertEqual(set(themes[0]["colors"]), set(sync_h4_themes.THEME_FIELDS))

    def test_uses_local_fallback_when_upstream_is_unavailable(self):
        stderr = io.StringIO()
        with patch.object(
            sync_h4_themes,
            "download_source",
            side_effect=urllib.error.URLError("offline"),
        ), redirect_stderr(stderr):
            themes, source = sync_h4_themes.load_themes()

        self.assertEqual(source, "local fallback snapshot")
        self.assertEqual(len(themes), 5)
        self.assertIn("using local fallback snapshot", stderr.getvalue())

    def test_does_not_use_fallback_for_invalid_upstream_data(self):
        with patch.object(sync_h4_themes, "download_source", return_value="invalid"):
            with self.assertRaisesRegex(ValueError, "could not find the dt_themes"):
                sync_h4_themes.load_themes()

    def test_parses_theme_names_and_all_rgb_fields(self):
        themes = sync_h4_themes.parse_themes(THEME_SOURCE)

        self.assertEqual([theme["name"] for theme in themes], ["DT", "DAY"])
        self.assertEqual(themes[0]["colors"]["bg"], (0, 0, 0))
        self.assertEqual(themes[0]["colors"]["two-line"], (43, 44, 45))

    def test_rejects_changed_upstream_theme_layout(self):
        with self.assertRaisesRegex(ValueError, "expected 16"):
            sync_h4_themes.parse_themes(
                'const dt_theme_t dt_themes[1] = {\n'
                '  { "DT", DT_RGB(0,0,0) },\n'
                '};\n'
            )

    def test_generates_options_and_webgui_colors_from_upstream(self):
        template = (
            "<select>\n"
            f"{sync_h4_themes.THEME_OPTIONS_START}\nold option\n"
            f"{sync_h4_themes.THEME_OPTIONS_END}\n</select>\n"
            "const themes = [\n"
            f"{sync_h4_themes.THEME_DATA_START}\nold theme\n"
            f"{sync_h4_themes.THEME_DATA_END}\n];"
        )

        output = sync_h4_themes.render_template(
            template, sync_h4_themes.parse_themes(THEME_SOURCE)
        )

        self.assertIn('<option value="DAY">DAY</option>', output)
        self.assertIn('"scheme":"light"', output)
        self.assertIn('"two-line":[43,44,45]', output)
        self.assertNotIn("old option", output)
        self.assertNotIn("old theme", output)


if __name__ == "__main__":
    unittest.main()