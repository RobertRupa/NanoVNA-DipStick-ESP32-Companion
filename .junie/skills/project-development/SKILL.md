---
name: project-development
description: Navigate the NanoVNA DipStick Companion architecture, find canonical sources, and select focused validation for project changes.
---

# Project development

Use this skill to orient changes across the firmware, embedded interfaces, development tools, and tests. Keep repository guidance and documentation in English.

## Project map and source of truth

- The root `CMakeLists.txt` defines the ESP-IDF project. `main/CMakeLists.txt` registers firmware sources and controls embedded assets and build-time generation.
- Firmware implementation lives in `main/`. For a WebGUI/API change, trace the page request or payload into its route and handler in `main/web_server.c`, then follow the relevant service or protocol module and its response path.
- `main/webgui.html` is the embedded Companion WebGUI template. `main/CMakeLists.txt` synchronizes H4 theme data into a build-directory copy before embedding it; edit the checked-in template, not generated build output.
- `main/dipdesk.html` is embedded separately. `webflasher/` is a distinct installation UI and is not the firmware-hosted WebGUI.
- `docs/wiki/` contains the source articles for offline wiki assets. `tools/generate_wiki_assets.py` generates the embedded assets during the component build; update source articles rather than generated files.
- `tools/` contains development utilities and tests, including Python `unittest` cases, standalone Node.js scripts, and host-compiled C test programs paired with firmware modules.
- `README.md` and `docs/github-wiki/` are user-facing documentation. Use them for supported behavior, setup, build, and release procedures; `docs/github-wiki/Build-and-Release.md` is the detailed build reference.

## Change discovery workflow

1. Identify which user-visible surface or firmware behavior owns the change, then find its canonical source in the map above. Do not assume similarly named generated files or top-level UI files are authoritative.
2. Follow the existing implementation from UI/API route through firmware handler, service, and protocol as applicable. Check the peer or payload contract before changing a boundary.
3. Find a nearby test for the changed module, and update or add focused coverage with the implementation. Review applicable user-facing documentation for functional changes as required by the root `AGENTS.md`.
4. Choose validation for the changed layer below. Consult the linked specialist skill before device, serial, flashing, or other hardware-sensitive work.

## Test and validation map

| Change area | Start with | What it covers |
| --- | --- | --- |
| Python tools and host-side logic | `python -B -m unittest discover -s tools -p 'test_*.py'` from the repository root; narrow to a relevant module such as `python -m unittest tools.test_dtapi_server` | Python tests discovered under `tools/`; use the smallest applicable test first. |
| Standalone browser-side JavaScript | `node tools/test_dipdesk_analysis.js` | The script runs its own Node.js assertions and is not part of Python discovery. |
| C protocol or module logic | `tools/test_sd_file_protocol.c` with `main/sd_file_protocol.c`, or `tools/test_serial_console_protocol.c` with `main/serial_console_protocol.c` | Host-compiled test harnesses validate C logic without an ESP32. Follow the host-test compile/run procedure in the [serial link skill](../serial-link-check/SKILL.md). |
| Firmware/component or embedded asset changes | Build the affected ESP-IDF target | Required when validating firmware compilation or generated/embedded assets; use the [ESP-IDF build skill](../esp-idf-build/SKILL.md) and build guidance in the [README](../../../README.md) and [Build and release](../../../docs/github-wiki/Build-and-Release.md). |
| Embedded WebGUI, REST API, device, or physical serial behavior | Select the matching specialist procedure | Use [embedded WebGUI checks](../embedded-webgui-check/SKILL.md), [device API checks](../device-api-check/SKILL.md), [serial link checks](../serial-link-check/SKILL.md), [local DTAPI testing](../dtapi-local-test/SKILL.md), or [ESP32 flashing](../esp32-flashing/SKILL.md), as applicable. |

Python, Node.js, and host C tests cover different layers; passing one does not validate the others or prove physical-device behavior. Keep C test binaries in an ignored build directory, not beside source files. Follow specialist safety guidance and do not perform state-changing hardware actions unless requested.