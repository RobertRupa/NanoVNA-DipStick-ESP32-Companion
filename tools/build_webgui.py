#!/usr/bin/env python3

import argparse
import json
from pathlib import Path, PurePosixPath
import re
import sys


STYLE_MODULES = (
    "styles/base.css",
    "styles/components.css",
    "styles/views.css",
)
BODY_MODULES = (
    "components/shell.html",
    "views/companion.html",
    "components/navigation.html",
    "views/measurements.html",
    "views/h4-controls.html",
    "views/sd-files.html",
    "views/settings.html",
)
SCRIPT_MODULES = (
    "components/dom.js",
    "components/navigation.js",
    "components/typography.js",
    "core/app_window.js",
    "core/app_sidebar.js",
    "core/runtime.js",
    "core/api.js",
    "core/assets.js",
    "views/runtime.js",
)
PLACEHOLDERS = {
    "styles": "{{WEBGUI_STYLES}}",
    "body": "{{WEBGUI_BODY}}",
    "scripts": "{{WEBGUI_SCRIPTS}}",
}
EXTERNAL_RUNTIME_RE = re.compile(
    r"<(?:script\b[^>]*\bsrc\s*=|link\b[^>]*\bhref\s*=)", re.IGNORECASE
)


class WebGUIBuildError(ValueError):
    pass


def _validate_module_paths(modules):
    normalized = []
    seen = set()
    for module in modules:
        path = PurePosixPath(module)
        if path.is_absolute() or ".." in path.parts or not path.parts:
            raise WebGUIBuildError(f"invalid WebGUI module path: {module!r}")
        key = path.as_posix()
        if key in seen:
            raise WebGUIBuildError(f"duplicate WebGUI module: {key}")
        seen.add(key)
        normalized.append(key)
    return normalized


def _load_modules(source_root, modules, label):
    paths = _validate_module_paths(modules)
    contents = []
    for relative_path in paths:
        path = source_root / relative_path
        if not path.is_file():
            raise WebGUIBuildError(f"missing {label} module: {relative_path}")
        try:
            contents.append(path.read_text(encoding="utf-8").rstrip())
        except (OSError, UnicodeError) as error:
            raise WebGUIBuildError(f"cannot read {label} module {relative_path}: {error}") from error
    return "\n".join(contents) + "\n"


def _replace_placeholder(template, placeholder, replacement):
    if template.count(placeholder) != 1:
        raise WebGUIBuildError(
            f"WebGUI shell must contain exactly one {placeholder} placeholder"
        )
    return template.replace(placeholder, replacement, 1)


def validate_document(document):
    for tag in ("html", "head", "body", "style", "script"):
        if len(re.findall(rf"<{tag}(?:\s|>)", document, re.IGNORECASE)) != 1:
            raise WebGUIBuildError(f"generated WebGUI must contain exactly one <{tag}> tag")
        if len(re.findall(rf"</{tag}\s*>", document, re.IGNORECASE)) != 1:
            raise WebGUIBuildError(f"generated WebGUI must contain exactly one </{tag}> tag")
    if EXTERNAL_RUNTIME_RE.search(document):
        raise WebGUIBuildError("generated WebGUI must not request external CSS or JavaScript")
    if any(placeholder in document for placeholder in PLACEHOLDERS.values()):
        raise WebGUIBuildError("generated WebGUI contains an unresolved module placeholder")


def build_webgui(
    template_path,
    source_root,
    *,
    style_modules=STYLE_MODULES,
    body_modules=BODY_MODULES,
    script_modules=SCRIPT_MODULES,
):
    template_path = Path(template_path)
    source_root = Path(source_root)
    try:
        template = template_path.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise WebGUIBuildError(f"cannot read WebGUI shell {template_path}: {error}") from error

    styles = _load_modules(source_root, style_modules, "style")
    body = _load_modules(source_root, body_modules, "body")
    scripts = _load_modules(source_root, script_modules, "script")
    document = _replace_placeholder(template, PLACEHOLDERS["styles"], styles)
    document = _replace_placeholder(document, PLACEHOLDERS["body"], body)
    document = _replace_placeholder(document, PLACEHOLDERS["scripts"], scripts)
    validate_document(document)
    return document


def write_if_changed(output_path, content):
    output_path = Path(output_path)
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


def extract_legacy_page(template_path, source_root):
    """Split the original single-file page once into the checked-in source modules."""
    template_path = Path(template_path)
    source_root = Path(source_root)
    try:
        page = template_path.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise WebGUIBuildError(f"cannot read legacy WebGUI {template_path}: {error}") from error

    output_paths = [source_root / path for path in (
        *STYLE_MODULES, *BODY_MODULES, *SCRIPT_MODULES
    )]
    existing = [path for path in output_paths if path.exists()]
    if existing:
        raise WebGUIBuildError(f"refusing to overwrite WebGUI modules: {existing[0]}")

    style_open = page.index("<style>")
    style_content_start = style_open + len("<style>")
    style_close = page.index("</style>", style_content_start)
    body_open = page.index("<body>", style_close)
    body_content_start = body_open + len("<body>")
    script_open = page.index("<script>", body_content_start)
    script_content_start = script_open + len("<script>")
    script_close = page.index("</script>", script_content_start)

    css = page[style_content_start:style_close].strip("\n")
    component_start = css.find("    .asset-loader {")
    view_start = css.find("    .metrics {")
    if component_start < 0 or view_start <= component_start:
        raise WebGUIBuildError("legacy WebGUI CSS section boundaries are not recognized")
    styles = (
        css[:component_start],
        css[component_start:view_start],
        css[view_start:],
    )

    body_markup = page[body_content_start:script_open].strip("\n")
    main_open = '<main id="appContent" class="hidden">'
    main_start = body_markup.find(main_open)
    main_close = body_markup.rfind("</main>")
    if main_start < 0 or main_close < main_start:
        raise WebGUIBuildError("legacy WebGUI application view boundary was not found")
    main_end = main_close + len("</main>")
    shell_markup = body_markup[:main_start].rstrip()
    view_markup = body_markup[main_start:main_end].strip()
    if body_markup[main_end:].strip():
        raise WebGUIBuildError("legacy WebGUI has unexpected content after the application view")

    script = page[script_content_start:script_close].strip("\n")
    dom_lookup = "    const byId = id => document.getElementById(id);"
    if script.count(dom_lookup) != 1:
        raise WebGUIBuildError("legacy WebGUI DOM helper boundary was not recognized")
    script = script.replace(dom_lookup + "\n", "", 1)

    shell_prefix = page[:style_open]
    head_tail = page[style_close + len("</style>"):body_open]
    document_tail = page[script_close + len("</script>"):]
    shell = (
        shell_prefix + "<style>\n{{WEBGUI_STYLES}}\n  </style>" + head_tail
        + "<body>\n{{WEBGUI_BODY}}\n  <script>\n{{WEBGUI_SCRIPTS}}\n  </script>"
        + document_tail
    )

    module_contents = {
        STYLE_MODULES[0]: styles[0],
        STYLE_MODULES[1]: styles[1],
        STYLE_MODULES[2]: styles[2],
        BODY_MODULES[0]: shell_markup,
        BODY_MODULES[1]: view_markup,
        SCRIPT_MODULES[0]: dom_lookup,
        SCRIPT_MODULES[1]: script,
    }
    try:
        for relative_path in (*STYLE_MODULES, *BODY_MODULES, *SCRIPT_MODULES):
            write_if_changed(source_root / relative_path, module_contents[relative_path] + "\n")
        write_if_changed(template_path, shell)
    except OSError as error:
        raise WebGUIBuildError(f"cannot write modular WebGUI sources: {error}") from error


def refactor_legacy_sources(source_root):
    """Split the initial Companion page/runtime and remove its parallel LCD renderer."""
    source_root = Path(source_root)
    view_path = source_root / "views" / "companion.html"
    runtime_path = source_root / "core" / "runtime.js"
    try:
        markup = view_path.read_text(encoding="utf-8")
        script = runtime_path.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as error:
        raise WebGUIBuildError(f"cannot read legacy Companion sources: {error}") from error

    new_paths = (
        "components/navigation.html",
        "components/navigation.js",
        "components/typography.js",
        "core/api.js",
        "core/assets.js",
        "views/measurements.html",
        "views/h4-controls.html",
        "views/sd-files.html",
        "views/settings.html",
        "views/runtime.js",
    )
    existing = [source_root / path for path in new_paths if (source_root / path).exists()]
    if existing:
        raise WebGUIBuildError(f"refusing to overwrite modular Companion sources: {existing[0]}")

    markers = {
        "main": '<main id="appContent" class="hidden">',
        "capabilities": '<section id="detectedCapabilities"',
        "h4": '<details id="h4Controls"',
        "templates": '<template id="capability-scan">',
        "sd-files": '<details id="sdFilesPanel"',
        "settings": '<details class="card" aria-labelledby="serialSettingsTitle">',
        "end": "</main>",
    }
    positions = {name: markup.find(marker) for name, marker in markers.items()}
    if (any(position < 0 for position in positions.values()) or
            list(positions.values()) != sorted(positions.values()) or
            markup[:positions["main"]].strip() or
            markup[positions["end"] + len(markers["end"]):].strip()):
        raise WebGUIBuildError("legacy Companion view boundaries are not recognized")
    status_markup = markup[positions["capabilities"]:positions["h4"]].strip()
    h4_markup = markup[positions["h4"]:positions["templates"]].strip()
    template_markup = markup[positions["templates"]:positions["sd-files"]].strip()
    sd_files_markup = markup[positions["sd-files"]:positions["settings"]].strip()
    settings_markup = markup[positions["settings"]:positions["end"]].strip()
    if not all((status_markup, h4_markup, template_markup, sd_files_markup, settings_markup)):
        raise WebGUIBuildError("legacy Companion view contains an empty feature section")

    main_view = markers["main"]
    measurements_view = (
        '  <section id="measurementsView" data-ui-view="measurements">\n'
        f"{status_markup}\n{template_markup}\n  </section>"
    )
    h4_view = f'  <section id="h4View" data-ui-view="h4">\n{h4_markup}\n  </section>'
    sd_files_view = f'  <section id="sdFilesView" data-ui-view="files">\n{sd_files_markup}\n  </section>'
    settings_view = (
        f'  <section id="settingsView" data-ui-view="settings">\n{settings_markup}\n  </section>\n</main>'
    )

    lcd_start = script.find("    async function drawBitmapText(")
    lcd_end = script.find("    async function applySelectedSdTheme(name) {", lcd_start)
    if lcd_start < 0 or lcd_end <= lcd_start:
        raise WebGUIBuildError("legacy LCD renderer boundaries are not recognized")
    script = script[:lcd_start] + script[lcd_end:]

    def replace_once(value, old, new, label):
        if value.count(old) != 1:
            raise WebGUIBuildError(f"legacy runtime {label} boundary is not recognized")
        return value.replace(old, new, 1)

    script, matches = re.subn(
        r"    function setLcdStatus\(message\) \{\n.*?\n    \}\n\n",
        "", script, count=1, flags=re.DOTALL,
    )
    if matches != 1:
        raise WebGUIBuildError("legacy LCD status helper was not found")
    script, matches = re.subn(
        r"    function applyEmbeddedLcdFallback\(themeName, message\) \{\n.*?\n    \}\n",
        "    function applyEmbeddedThemeFallback(themeName, message) {\n"
        "      clearBitmapTypography();\n"
        "      clearSdThemeOverrides();\n"
        "      sdActiveTheme = null;\n"
        "      sdActiveThemeTokens = null;\n"
        "      applyTheme(themeName);\n"
        "      renderCompanionNavigation(null);\n"
        "      byId('assetLoadStatus').textContent = message ||\n"
        "        'Using the embedded fallback theme; browser text remains available.';\n"
        "    }\n",
        script, count=1, flags=re.DOTALL,
    )
    if matches != 1:
        raise WebGUIBuildError("legacy fallback theme helper was not found")
    script = script.replace("applyEmbeddedLcdFallback", "applyEmbeddedThemeFallback")
    script = script.replace("function applySdTheme(theme) {", "async function applySdTheme(theme) {", 1)
    script = replace_once(
        script,
        "      const controls = sdAssetCache.get(`${root}/controls.json`)?.value;\n"
        "      if (!css || !metadata || metadata.id !== theme.id || !tokens || !layout || !controls)\n"
        "        throw new Error('Theme stylesheet, metadata, design tokens, layout, or controls are unavailable.');",
        "      const controls = sdAssetCache.get(`${root}/controls.json`)?.value;\n"
        "      const screens = sdAssetCache.get(`${root}/screens.json`)?.value;\n"
        "      if (!css || !metadata || metadata.id !== theme.id || !tokens || !layout || !controls || !screens)\n"
        "        throw new Error('Theme stylesheet, metadata, tokens, layout, controls, or view roles are unavailable.');",
        "global theme inputs",
    )
    script = replace_once(
        script,
        "      style.textContent = css;\n      for (const [name, value] of Object.entries(tokens.colors))",
        "      clearBitmapTypography();\n      style.textContent = css;\n"
        "      for (const [name, value] of Object.entries(tokens.colors))",
        "theme replacement",
    )
    script = replace_once(
        script,
        "      sdActiveTheme = theme;\n      sdActiveThemeTokens = tokens;\n"
        "      byId('lcdThemeBadge').textContent = theme.name;\n"
        "      setLcdStatus(`${theme.name} theme · ${sdActiveFontVariant?.directory || 'embedded'} bitmap font set`);",
        "      sdActiveTheme = theme;\n      sdActiveThemeTokens = tokens;\n"
        "      renderCompanionNavigation(screens);\n"
        "      await applyBitmapTypography();",
        "LCD theme status",
    )

    script = re.sub(r"(?m)^\s*await renderLcdWorkspace\(\);\s*\n", "", script)
    script = re.sub(r"(?m)^\s*refreshVisibleLcdScreen\(\);\s*\n", "", script)
    script = re.sub(
        r"(?m)^\s*byId\('lcdScreenCanvas'\)\.addEventListener\('click', handleLcdDisplayClick\);\s*\n",
        "", script,
    )
    script = script.replace("      lcdScreenCatalog = [];\n      lcdSelectedScreenId = 0;\n", "")
    script = re.sub(r"(?m)^\s*let lcdScreenCatalog = \[\];\s*\n", "", script)
    script = re.sub(r"(?m)^\s*let lcdSelectedScreenId = 0;\s*\n", "", script)
    script = script.replace(
        "      sdBitmapFontImages.clear();",
        "      clearBitmapTypography();\n"
        "      for (const font of sdBitmapFontImages.values()) URL.revokeObjectURL(font.objectUrl);\n"
        "      sdBitmapFontImages.clear();",
        1,
    )
    source_font_task = (
        "          for (const sourceFont of ['BIG.FNT', 'BODYB.FNT', 'HUGE.FNT', 'TITLE.FNT']) {\n"
        "            tasks.push({path: `dipstick/fonts/${sourceFont}`, kind: 'blob', label: `${sourceFont} LCD source font`});\n"
        "          }\n"
    )
    if source_font_task in script:
        script = script.replace(source_font_task, "", 1)
    script = script.replace(
        "Loading selected theme, bitmap fonts, and LCD sources",
        "Loading the selected global theme and bitmap font roles",
    )
    script = script.replace("LCD resources ready:", "Theme and typography resources ready:")
    script = script.replace("LCD source files still use", "font roles still use")
    script = script.replace("LCD source files", "font resources")
    script = script.replace("LCD source fonts", "compatible source fonts")
    script = script.replace("Loading NanoVNA-DipStick LCD resources", "Loading NanoVNA-DipStick theme and typography resources")
    script = script.replace("LCD resource loading progress", "Theme resource loading progress")

    fetch_marker = "    async function fetchWithTimeout(path"
    assets_marker = "    function clearCompanionAssetCache()"
    views_marker = "    function updateSdControls()"
    if any(script.count(marker) != 1 for marker in (fetch_marker, assets_marker, views_marker)):
        raise WebGUIBuildError("legacy runtime module boundaries are not recognized")
    fetch_start = script.index(fetch_marker)
    assets_start = script.index(assets_marker)
    views_start = script.index(views_marker)
    if not fetch_start < assets_start < views_start:
        raise WebGUIBuildError("legacy runtime module boundaries are out of order")
    modules = {
        "core/runtime.js": script[:fetch_start].strip() + "\n",
        "core/api.js": script[fetch_start:assets_start].strip() + "\n",
        "core/assets.js": script[assets_start:views_start].strip() + "\n",
        "views/runtime.js": script[views_start:].strip() + "\n",
        "views/companion.html": main_view + "\n",
        "views/measurements.html": measurements_view + "\n",
        "views/h4-controls.html": h4_view + "\n",
        "views/sd-files.html": sd_files_view + "\n",
        "views/settings.html": settings_view + "\n",
    }

    repository_root = source_root.parents[1]
    theme_root = repository_root / "sdcard" / "companion" / "theme" / "dipstick"
    try:
        index = json.loads((theme_root / "index.json").read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise WebGUIBuildError(f"cannot read theme index for screen role migration: {error}") from error
    role_names = (
        ("measurements", "Measurements"),
        ("h4", "NanoVNA-H4"),
        ("files", "SD files"),
        ("settings", "Settings"),
    )
    try:
        for theme in index["themes"]:
            screens = {
                "format": "dipstick-companion-screen-roles-v2",
                "theme": theme["id"],
                "views": [{"id": role, "label": label} for role, label in role_names],
            }
            screens_path = theme_root / theme["directory"] / "screens.json"
            modules[f"__screens__/{theme['directory']}/screens.json"] = json.dumps(
                screens, ensure_ascii=False, indent=2
            ) + "\n"
        for relative_path, content in modules.items():
            if relative_path.startswith("__screens__/"):
                destination = theme_root / relative_path.removeprefix("__screens__/")
            else:
                destination = source_root / relative_path
            write_if_changed(destination, content)
    except (OSError, KeyError, TypeError) as error:
        raise WebGUIBuildError(f"cannot write modular Companion sources: {error}") from error


def main(argv=None):
    parser = argparse.ArgumentParser(description="Build the embedded Companion WebGUI bundle.")
    parser.add_argument("--template", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument(
        "--refactor-legacy",
        action="store_true",
        help="split the existing Companion views/runtime and remove the obsolete LCD renderer",
    )
    args = parser.parse_args(argv)

    try:
        if args.refactor_legacy:
            if args.output is not None:
                parser.error("--output cannot be used with --refactor-legacy")
            refactor_legacy_sources(args.source_root)
            print(f"Refactored Companion views and runtime under {args.source_root}.")
            return 0
        if args.output is None:
            parser.error("--output is required unless --refactor-legacy is used")
        document = build_webgui(args.template, args.source_root)
        changed = write_if_changed(args.output, document)
    except (OSError, UnicodeError, WebGUIBuildError) as error:
        print(f"WebGUI build failed: {error}", file=sys.stderr)
        return 1

    print(f"WebGUI bundle {'updated' if changed else 'already current'}: {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())