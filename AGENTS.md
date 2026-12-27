# Instructions for coding agents

## Project map and change discovery

- Start with [the project development skill](.junie/skills/project-development/SKILL.md) for the architecture map, source-of-truth locations, and test-selection guidance.
- The root `CMakeLists.txt` defines the ESP-IDF project; `main/` contains firmware and embedded UI sources, `tools/` contains development utilities and tests, `docs/` contains project and user documentation, and `webflasher/` is a separate web application.
- Before editing, locate the canonical source for the requested behavior, trace its existing implementation path, and find a nearby test or validation procedure. Consult the matching specialist skill before building, testing, flashing, or exercising hardware.
- Use the focused procedures for [ESP-IDF builds](.junie/skills/esp-idf-build/SKILL.md), [embedded WebGUI checks](.junie/skills/embedded-webgui-check/SKILL.md), [device API checks](.junie/skills/device-api-check/SKILL.md), [serial checks](.junie/skills/serial-link-check/SKILL.md), [ESP32 flashing](.junie/skills/esp32-flashing/SKILL.md), and [local DTAPI testing](.junie/skills/dtapi-local-test/SKILL.md).

## Keep documentation in sync with functionality

- For every user-visible functionality change, review and update `README.md`, the relevant technical documentation, and the corresponding pages under `docs/github-wiki/` so they describe the implemented behavior, setup, limitations, and API changes accurately.
- Update the documentation index or links when adding, removing, or renaming wiki pages. Do not edit unrelated documentation pages; if a documentation source does not apply to a change, leave it unchanged.
- Keep documentation in English and validate that examples, endpoint names, configuration options, and limits match the implementation.
- Include the documentation updates in the same change as the functionality. If no documentation update is applicable, state why in the completion summary.