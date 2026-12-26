#!/usr/bin/env python3

import argparse
import html
import http.client
import json
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path


SOURCE_URL = (
    "https://raw.githubusercontent.com/HamRadioDude/NanoVNA-DipStick/"
    "main/vna_modules/dt_screens.c"
)
FALLBACK_THEMES_PATH = Path(__file__).resolve().with_name("h4_themes_fallback.json")
MAX_SOURCE_BYTES = 2 * 1024 * 1024
THEME_FIELDS = (
    "bg",
    "panel",
    "text",
    "strong",
    "muted",
    "para",
    "border",
    "rule",
    "accent",
    "accent-text",
    "on-accent",
    "good",
    "warn",
    "trace",
    "band-fill",
    "two-line",
)
THEME_TABLE_RE = re.compile(
    r"const\s+dt_theme_t\s+dt_themes\s*\[[^]]+\]\s*=\s*\{(.*?)^\};",
    re.DOTALL | re.MULTILINE,
)
THEME_ENTRY_RE = re.compile(r'\{\s*"([^"\r\n]+)"\s*,(.*?)\}', re.DOTALL)
RGB_RE = re.compile(
    r"DT_RGB\s*\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\)"
)
THEME_NAME_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9 _-]{0,31}\Z")
THEME_OPTIONS_START = "<!-- H4_THEME_OPTIONS_START -->"
THEME_OPTIONS_END = "<!-- H4_THEME_OPTIONS_END -->"
THEME_DATA_START = "// H4_THEME_DATA_START"
THEME_DATA_END = "// H4_THEME_DATA_END"


def parse_themes(source):
    table_match = THEME_TABLE_RE.search(source)
    if table_match is None:
        raise ValueError("could not find the dt_themes table in dt_screens.c")

    themes = []
    for entry_match in THEME_ENTRY_RE.finditer(table_match.group(1)):
        name, entry_body = entry_match.groups()
        rgb_values = [tuple(map(int, rgb)) for rgb in RGB_RE.findall(entry_body)]
        themes.append(_validated_theme(name, rgb_values))

    if not themes:
        raise ValueError("the dt_themes table contains no themes")
    return themes


def _validated_theme(name, rgb_values):
    if not isinstance(name, str) or not THEME_NAME_RE.fullmatch(name):
        raise ValueError(f"unsupported NanoVNA-H4 theme name: {name!r}")
    if len(rgb_values) != len(THEME_FIELDS):
        raise ValueError(
            f"theme {name!r} has {len(rgb_values)} colors; "
            f"expected {len(THEME_FIELDS)}"
        )
    if any(
        type(channel) is not int or channel < 0 or channel > 255
        for rgb in rgb_values
        for channel in rgb
    ):
        raise ValueError(f"theme {name!r} contains an invalid color channel")

    return {"name": name, "colors": dict(zip(THEME_FIELDS, rgb_values))}


def parse_fallback_themes(path):
    fallback = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(fallback, list) or not fallback:
        raise ValueError("local NanoVNA-H4 theme snapshot must be a non-empty list")

    themes = []
    for theme in fallback:
        if not isinstance(theme, dict) or set(theme) != {"name", "colors"}:
            raise ValueError("local NanoVNA-H4 theme snapshot has an invalid theme entry")
        colors = theme["colors"]
        if not isinstance(colors, dict) or set(colors) != set(THEME_FIELDS):
            raise ValueError(f"local NanoVNA-H4 theme {theme.get('name')!r} has invalid colors")

        rgb_values = [colors[field] for field in THEME_FIELDS]
        if any(not isinstance(rgb, list) or len(rgb) != 3 for rgb in rgb_values):
            raise ValueError(f"local NanoVNA-H4 theme {theme.get('name')!r} has invalid RGB values")
        themes.append(_validated_theme(theme["name"], rgb_values))

    return themes


def _linear_channel(value):
    value /= 255
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def _color_scheme(background):
    red, green, blue = (_linear_channel(channel) for channel in background)
    luminance = 0.2126 * red + 0.7152 * green + 0.0722 * blue
    return "light" if luminance > 0.5 else "dark"


def _render_theme(theme):
    colors = theme["colors"]
    web_colors = dict(colors)
    return {
        "name": theme["name"],
        "scheme": _color_scheme(colors["bg"]),
        "colors": web_colors,
    }


def _replace_marked_block(template, start, end, replacement):
    if template.count(start) != 1 or template.count(end) != 1:
        raise ValueError(f"template must contain exactly one {start} and {end}")
    start_index = template.index(start) + len(start)
    end_index = template.index(end)
    if end_index < start_index:
        raise ValueError(f"template marker order is invalid for {start}")
    end_line_start = template.rfind("\n", 0, end_index) + 1
    return template[:start_index] + "\n" + replacement + "\n" + template[end_line_start:]


def render_template(template, themes):
    option_lines = [
        f'        <option value="{html.escape(theme["name"], quote=True)}">'
        f'{html.escape(theme["name"])}</option>'
        for theme in themes
    ]
    theme_lines = [
        "      "
        + json.dumps(
            _render_theme(theme), ensure_ascii=True, separators=(",", ":")
        )
        + ("," if index + 1 < len(themes) else "")
        for index, theme in enumerate(themes)
    ]
    output = _replace_marked_block(
        template, THEME_OPTIONS_START, THEME_OPTIONS_END, "\n".join(option_lines)
    )
    return _replace_marked_block(
        output, THEME_DATA_START, THEME_DATA_END, "\n".join(theme_lines)
    )


def download_source():
    request = urllib.request.Request(
        SOURCE_URL, headers={"User-Agent": "NanoVNA-DipStick-ESP32-Companion"}
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        source = response.read(MAX_SOURCE_BYTES + 1)
    if len(source) > MAX_SOURCE_BYTES:
        raise ValueError("upstream dt_screens.c exceeds the 2 MiB limit")
    return source.decode("utf-8")


def load_themes():
    try:
        return parse_themes(download_source()), "upstream main"
    except (http.client.HTTPException, OSError, urllib.error.URLError) as error:
        themes = parse_fallback_themes(FALLBACK_THEMES_PATH)
        print(
            f"Upstream NanoVNA-H4 theme download unavailable ({error}); "
            "using local fallback snapshot.",
            file=sys.stderr,
        )
        return themes, "local fallback snapshot"


def write_if_changed(output_path, content):
    output_path.parent.mkdir(parents=True, exist_ok=True)
    if output_path.exists() and output_path.read_text(encoding="utf-8") == content:
        return False

    temporary_path = output_path.with_name(output_path.name + ".tmp")
    try:
        temporary_path.write_text(content, encoding="utf-8", newline="\n")
        temporary_path.replace(output_path)
    finally:
        temporary_path.unlink(missing_ok=True)
    return True


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Sync the current upstream NanoVNA-H4 LCD themes."
    )
    parser.add_argument("--template", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)

    try:
        themes, source = load_themes()
        template = args.template.read_text(encoding="utf-8")
        changed = write_if_changed(args.output, render_template(template, themes))
    except (OSError, UnicodeError, ValueError, urllib.error.URLError) as error:
        print(f"NanoVNA-H4 theme sync failed: {error}", file=sys.stderr)
        return 1

    status = "updated" if changed else "already current"
    print(f"WebGUI NanoVNA-H4 themes {status} ({len(themes)} themes from {source}).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())