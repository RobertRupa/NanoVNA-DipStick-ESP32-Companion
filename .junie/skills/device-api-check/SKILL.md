---
name: device-api-check
description: Perform safe, authenticated smoke checks of the NanoVNA DipStick Companion REST API without changing device or H4 state.
---

# Device REST API smoke checks

Use this skill to inspect API availability, authentication, reported device state, or read-only diagnostics. Use only a device and network the user authorized.

Keep all documentation and project files created or edited for this repository in English, including comments, user-facing text, and generated release notes.

## Safe check sequence

1. Set the base URL to the user's local device address (the setup AP defaults to `http://192.168.4.1`). The API is plain HTTP; stay on a trusted local network.
2. Start with the public, read-only status endpoint:

   ```sh
   BASE_URL="${BASE_URL:-http://192.168.4.1}"
   curl --fail-with-body --silent --show-error "$BASE_URL/api/v1/status" | jq .
   ```

3. For protected GETs, obtain/use a session token without echoing it. Use credentials only when supplied or confirmed by the user; do not assume the documented default is still active. If credentials must be entered, use the approved secure terminal flow, never ask the user to paste them into chat.
4. With an authorized token, check read-only endpoints such as `/api/v1/board-info`, `/api/v1/capabilities`, `/api/v1/wifi/status`, and `/api/v1/serial/settings`:

   ```sh
   curl --fail-with-body --silent --show-error \
     -H "Authorization: Bearer ${TOKEN}" \
     "$BASE_URL/api/v1/board-info" | jq .
   ```

   `/api/v1/board-info` is authenticated in the current server implementation even if it is not yet listed in the README API table. Unset the token when finished.
5. If testing access control, an unauthenticated request to a protected GET should be rejected; do not treat that expected rejection as an API outage. Capture HTTP status and a redacted response, not secrets.

## Boundaries

- Keep smoke checks read-only apart from the login exchange. Do not call OTA, credentials, Wi-Fi connect/forget, UART baud changes, calibration, scan/tune, saved-result writes/deletes, STM32 reset/bootloader/firmware, or serial settings POST unless the user explicitly requested that operation.
- Never put a token in a URL, source file, screenshot, test fixture, or committed shell history; do not expose passwords or Wi-Fi credentials in output.
- Avoid request loops or rapid polling. Use the README and current route handlers as the endpoint contract; report firmware/documentation mismatches rather than guessing.

## Report

Include the base URL with sensitive path/query data removed, endpoint and HTTP result, whether authorization was required, and relevant sanitized JSON fields. Distinguish transport failures, authentication failures, server errors, and invalid-request responses.