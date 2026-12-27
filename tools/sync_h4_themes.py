#!/usr/bin/env python3

import argparse
import html
import http.client
import json
import re
import struct
import sys
import urllib.error
import urllib.request
from pathlib import Path


SOURCE_URL = (
    "https://raw.githubusercontent.com/HamRadioDude/NanoVNA-DipStick/"
    "main/vna_modules/dt_screens.c"
)
FALLBACK_THEMES_PATH = Path(__file__).resolve().with_name("h4_themes_fallback.json")
PROJECT_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_THEME_ROOT = PROJECT_ROOT / "sdcard" / "companion" / "theme" / "dipstick"
DEFAULT_FONT_ROOT = PROJECT_ROOT / "sdcard" / "companion" / "fonts"
DEFAULT_SOURCE_FONT_ROOT = PROJECT_ROOT / "sdcard" / "dipstick" / "fonts"
MAX_SOURCE_BYTES = 2 * 1024 * 1024
MAX_FONT_FILE_BYTES = 8 * 1024 * 1024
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
THEME_PROFILE_IDS = {
    "dt": "DT",
    "night": "NIGHT",
    "day": "DAY",
    "phosphor": "PHOSPHOR",
    "cb-safe": "CB SAFE",
}
COLOR_TOKEN_KEYS = (
    "bg", "panel", "text", "strong", "muted", "para", "border", "rule",
    "accent", "accent_text", "on_accent", "good", "warn", "trace_color",
    "band_fill", "two_line",
)
FONT_NAMES = (
    "dt_font_huge", "dt_font_title", "dt_font_big", "dt_font_body", "dt_font_bodyb",
    "dt_font_small", "dt_font_smallb", "dt_font_star16", "dt_font_star24",
)
FONT_ROLES = {
    "body": "dt_font_body",
    "heading": "dt_font_title",
    "label": "dt_font_big",
    "metric": "dt_font_big",
    "compact": "dt_font_body",
}
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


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


def _read_json(path, label):
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError(f"{label} is missing or invalid: {path}: {error}") from error
    if not isinstance(value, dict):
        raise ValueError(f"{label} must be a JSON object: {path}")
    return value


def _safe_font_file(value):
    return (
        isinstance(value, str)
        and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,63}", value) is not None
        and ".." not in value
    )


def _validate_theme_css(css, colors, theme_path):
    if ".dt-lcd" in css or re.search(r"@import|url\s*\(", css, re.IGNORECASE):
        raise ValueError(f"theme CSS must use global tokens and contain no external resources: {theme_path}")
    match = re.fullmatch(r"\s*:root\s*\{([\s\S]*)\}\s*", css)
    if not match:
        raise ValueError(f"theme CSS must contain only one :root token block: {theme_path}")
    declarations = {}
    for declaration in match.group(1).split(";"):
        declaration = declaration.strip()
        if not declaration:
            continue
        token = re.fullmatch(r"--([a-z][a-z0-9-]*)\s*:\s*(#[0-9a-f]{6})", declaration, re.IGNORECASE)
        if not token or token.group(1) in declarations:
            raise ValueError(f"theme CSS has an invalid or duplicate token: {theme_path}")
        declarations[token.group(1)] = token.group(2).lower()
    expected = {name.replace("_", "-"): value["css"].lower() for name, value in colors.items()}
    if declarations != expected:
        raise ValueError(f"theme CSS global colors do not match design tokens: {theme_path}")


def validate_theme_profiles(theme_root=DEFAULT_THEME_ROOT):
    theme_root = Path(theme_root)
    index = _read_json(theme_root / "index.json", "theme index")
    if index.get("format") != "dipstick-companion-theme-index-v1":
        raise ValueError("unsupported theme index format")
    entries = index.get("themes")
    if not isinstance(entries, list) or len(entries) != len(THEME_PROFILE_IDS):
        raise ValueError("theme index must contain exactly five profiles")
    profiles = {}
    for entry in entries:
        if not isinstance(entry, dict):
            raise ValueError("theme index has an invalid profile entry")
        theme_id = entry.get("id")
        directory = entry.get("directory")
        if (not isinstance(theme_id, str) or theme_id not in THEME_PROFILE_IDS or directory != theme_id or
                entry.get("name") != THEME_PROFILE_IDS[theme_id] or theme_id in profiles):
            raise ValueError("theme index does not match the five supported LCD profiles")
        profiles[theme_id] = entry
    if set(profiles) != set(THEME_PROFILE_IDS):
        raise ValueError("theme index is missing a supported profile")

    shared_contract = None
    for theme_id, entry in profiles.items():
        profile_root = theme_root / entry["directory"]
        metadata = _read_json(profile_root / "theme.json", f"{theme_id} theme metadata")
        tokens = _read_json(profile_root / "design-tokens.json", f"{theme_id} design tokens")
        layout = _read_json(profile_root / "layout.json", f"{theme_id} layout")
        screens = _read_json(profile_root / "screens.json", f"{theme_id} screens")
        controls = _read_json(profile_root / "controls.json", f"{theme_id} controls")
        css_path = profile_root / "theme.css"
        try:
            css = css_path.read_text(encoding="utf-8")
        except (OSError, UnicodeError) as error:
            raise ValueError(f"theme stylesheet is missing or invalid: {css_path}: {error}") from error

        if (metadata.get("format") != "dipstick-companion-theme-v1" or
                metadata.get("id") != theme_id or metadata.get("name") != entry["name"]):
            raise ValueError(f"invalid theme metadata identity: {profile_root}")
        colors = tokens.get("colors")
        if (tokens.get("format") != "dipstick-companion-design-tokens-v2" or
                tokens.get("theme") != theme_id or not isinstance(colors, dict) or
                set(colors) != set(COLOR_TOKEN_KEYS)):
            raise ValueError(f"invalid global design token contract: {profile_root}")
        for color in colors.values():
            if (not isinstance(color, dict) or
                    not isinstance(color.get("css"), str) or
                    re.fullmatch(r"#[0-9a-f]{6}", color["css"], re.IGNORECASE) is None or
                    not isinstance(color.get("rgb565"), str) or
                    re.fullmatch(r"0x[0-9a-f]{4}", color["rgb565"], re.IGNORECASE) is None):
                raise ValueError(f"invalid color token in {profile_root}")
        _validate_theme_css(css, colors, css_path)

        palette = metadata.get("palette")
        if (not isinstance(palette, dict) or set(palette) != set(COLOR_TOKEN_KEYS) or
                any(not isinstance(palette.get(name), dict) for name in COLOR_TOKEN_KEYS) or
                any(not isinstance(palette[name].get("css"), str) or
                    palette[name]["css"].lower() != colors[name]["css"].lower()
                    for name in COLOR_TOKEN_KEYS)):
            raise ValueError(f"theme metadata palette does not match design tokens: {profile_root}")

        typography = tokens.get("typography")
        families = typography.get("families") if isinstance(typography, dict) else None
        if (not isinstance(typography, dict) or not isinstance(families, dict) or
                set(families or {}) != {"huge", "title", "big", "body", "bodyb", "small", "smallb", "star16", "star24"} or
                set(families.values()) != set(FONT_NAMES) or
                typography.get("roles") != FONT_ROLES or
                typography.get("browserFallback") != "system-ui, sans-serif"):
            raise ValueError(f"invalid typography roles in {profile_root}")
        shape = tokens.get("shape")
        spacing = tokens.get("spacing")
        if (not isinstance(shape, dict) or
                not all(isinstance(shape.get(key), (int, float)) and not isinstance(shape.get(key), bool)
                        for key in ("cornerRadius", "outlineWidth", "selectionBarWidth")) or
                shape["cornerRadius"] < 0 or shape["outlineWidth"] <= 0 or shape["selectionBarWidth"] <= 0 or
                not isinstance(spacing, dict) or
                not all(isinstance(value, (int, float)) and not isinstance(value, bool) and value >= 0
                        for value in spacing.values()) or
                not {"softKeyGap", "softKeyInsetX", "softKeyInsetTop", "listTextLeft", "pageInsetMin",
                     "pageInsetMax", "sectionGap", "componentGap", "controlPaddingX", "controlPaddingY"}
                <= set(spacing) or spacing["pageInsetMax"] < spacing["pageInsetMin"]):
            raise ValueError(f"invalid shape or spacing contract in {profile_root}")

        web_layout = layout.get("webgui")
        if (layout.get("format") != "dipstick-companion-layout-v2" or
                layout.get("theme") != theme_id or not isinstance(layout.get("profiles"), list) or
                not layout["profiles"] or not isinstance(web_layout, dict) or
                set(web_layout) != {"contentMaxWidth", "mobileBreakpoint", "sectionGap"} or
                not all(isinstance(web_layout.get(key), int) and not isinstance(web_layout.get(key), bool)
                        and web_layout[key] > 0 for key in web_layout)):
            raise ValueError(f"invalid responsive layout contract in {profile_root}")
        for profile in layout["profiles"]:
            if (not isinstance(profile, dict) or not isinstance(profile.get("id"), str) or
                    not isinstance(profile.get("layout"), dict) or
                    not all(isinstance(profile["layout"].get(key), (int, float))
                            for key in ("width", "height")) or
                    not isinstance(profile.get("pixelScale"), (int, float)) or profile["pixelScale"] <= 0):
                raise ValueError(f"invalid LCD layout profile in {profile_root}")

        web_controls = controls.get("webgui")
        control_components = controls.get("components")
        if (controls.get("format") != "dipstick-companion-controls-v2" or
                controls.get("theme") != theme_id or not isinstance(control_components, dict) or
                not isinstance(control_components.get("softKeys"), dict) or
                control_components["softKeys"].get("maxCount") != 5 or
                not isinstance(web_controls, dict) or
                set(web_controls) != {"navigation", "card", "button", "field", "table", "status"} or
                not all(isinstance(web_controls.get(key), dict)
                        for key in ("navigation", "card", "button", "field", "table", "status")) or
                web_controls.get("navigation", {}).get("mode") != "responsive" or
                web_controls.get("table", {}).get("separator") != "rule" or
                not all(isinstance(web_controls[component].get(key), (int, float)) and
                        not isinstance(web_controls[component].get(key), bool)
                        for component, key in (("navigation", "minHeight"), ("card", "padding"),
                                               ("card", "radius"), ("button", "minHeight"),
                                               ("button", "radius"), ("field", "minHeight"),
                                               ("field", "radius"), ("table", "rowHeight")))):
            raise ValueError(f"invalid shared control variants in {profile_root}")
        screen_roles = screens.get("views")
        expected_roles = [
            {"id": "measurements", "label": "Measurements"},
            {"id": "h4", "label": "NanoVNA-H4"},
            {"id": "files", "label": "SD files"},
            {"id": "settings", "label": "Settings"},
        ]
        if (screens.get("format") != "dipstick-companion-screen-roles-v2" or
                screens.get("theme") != theme_id or screen_roles != expected_roles):
            raise ValueError(f"invalid global view-role definitions in {profile_root}")

        contract = (typography, shape, spacing, web_layout, web_controls)
        if shared_contract is None:
            shared_contract = contract
        elif contract != shared_contract:
            raise ValueError("theme profiles must share typography, layout, and component contracts")
    return tuple(profiles)


def validate_font_resources(font_root=DEFAULT_FONT_ROOT, source_font_root=DEFAULT_SOURCE_FONT_ROOT):
    font_root = Path(font_root)
    source_font_root = Path(source_font_root)
    index = _read_json(font_root / "fonts.json", "bitmap font index")
    variants = index.get("variants")
    if (index.get("format") != "dipstick-companion-font-index-v1" or
            not isinstance(variants, list) or len(variants) != 2 or
            not all(isinstance(variant, dict) and variant.get("displayScale") in (1.0, 1.5)
                    for variant in variants) or
            {variant["displayScale"] for variant in variants} != {1.0, 1.5}):
        raise ValueError("font index must provide the 1x and 1.5x variants")
    for variant in variants:
        if (not isinstance(variant, dict) or not _safe_font_file(variant.get("directory")) or
                variant.get("fontCount") != len(FONT_NAMES)):
            raise ValueError("font index contains an invalid density variant")
        variant_root = font_root / variant["directory"]
        font_set = _read_json(variant_root / "fonts.json", f"{variant['directory']} font set")
        fonts = font_set.get("fonts")
        if (font_set.get("format") != "dipstick-companion-font-set-v1" or
                font_set.get("displayScale") != variant["displayScale"] or
                not isinstance(fonts, list) or len(fonts) != len(FONT_NAMES) or
                not all(isinstance(font, dict) and isinstance(font.get("name"), str)
                        for font in fonts) or
                {font["name"] for font in fonts} != set(FONT_NAMES)):
            raise ValueError(f"font set is incomplete: {variant_root}")
        for font in fonts:
            if (not isinstance(font, dict) or not _safe_font_file(font.get("name")) or
                    not _safe_font_file(font.get("metadata")) or not _safe_font_file(font.get("atlas"))):
                raise ValueError(f"font set has an unsafe asset path: {variant_root}")
            metrics_path = variant_root / font["metadata"]
            metrics = _read_json(metrics_path, f"{font['name']} metrics")
            if (metrics.get("format") != "dipstick-companion-bitmap-font-v1" or
                    metrics.get("name") != font["name"] or metrics.get("atlas") != font["atlas"] or
                    metrics.get("bitmapScale") != variant["displayScale"] or
                    not isinstance(metrics.get("lineHeight"), (int, float)) or metrics["lineHeight"] <= 0 or
                    not isinstance(metrics.get("glyphs"), list) or not metrics["glyphs"]):
                raise ValueError(f"font metrics are invalid: {metrics_path}")
            atlas_path = variant_root / font["atlas"]
            try:
                atlas = atlas_path.read_bytes()
            except OSError as error:
                raise ValueError(f"font atlas is missing: {atlas_path}: {error}") from error
            if (len(atlas) < 24 or len(atlas) > MAX_FONT_FILE_BYTES or
                    atlas[:8] != PNG_SIGNATURE or atlas[12:16] != b"IHDR" or
                    struct.unpack(">I", atlas[8:12])[0] != 13):
                raise ValueError(f"font atlas is not a supported PNG: {atlas_path}")
            width, height = struct.unpack(">II", atlas[16:24])
            if not width or not height or width > 4096 or height > 4096 or width * height > 4194304:
                raise ValueError(f"font atlas dimensions are unsafe: {atlas_path}")

    for source_font in ("BIG.FNT", "BODYB.FNT", "HUGE.FNT", "TITLE.FNT"):
        path = source_font_root / source_font
        if not path.is_file() or path.stat().st_size == 0:
            raise ValueError(f"compatible original LCD font is missing: {path}")
    return tuple(variant["displayScale"] for variant in variants)


def validate_embedded_fallback(base_stylesheet=None):
    base_stylesheet = Path(base_stylesheet or PROJECT_ROOT / "main" / "webgui" / "styles" / "base.css")
    try:
        stylesheet = base_stylesheet.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise ValueError(f"embedded WebGUI fallback stylesheet is missing: {error}") from error
    root = re.search(r":root\s*\{([\s\S]*?)\}", stylesheet)
    required = {
        "bg", "panel", "text", "strong", "muted", "para", "border", "rule", "accent",
        "accent-text", "on-accent", "good", "warn", "trace-color", "band-fill", "two-line",
        "corner-radius", "outline-width", "selection-bar-width", "content-max-width", "section-gap",
        "component-gap", "page-inset-min", "page-inset-max", "control-padding-x", "control-padding-y",
        "card-padding", "card-radius", "button-min-height", "control-radius", "table-row-height",
        "font-family-body",
    }
    if not root or not required <= set(re.findall(r"--([a-z][a-z0-9-]*)\s*:", root.group(1))):
        raise ValueError("embedded fallback does not declare the complete global theme contract")
    fallback_themes = parse_fallback_themes(FALLBACK_THEMES_PATH)
    if [theme["name"] for theme in fallback_themes] != list(THEME_PROFILE_IDS.values()):
        raise ValueError("embedded fallback theme palettes do not match the five theme profiles")


def validate_theme_resources():
    validate_theme_profiles()
    validate_font_resources()
    validate_embedded_fallback()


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
        validate_theme_resources()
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