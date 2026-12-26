import getpass
import json
import time
import urllib.error
import urllib.request
from pathlib import Path


BASE_URL = "http://dipstick.local"
IMAGE_PATH = (
    Path(__file__).resolve().parents[1]
    / "build-junie-esp32c5-diagnostic-sd-removal"
    / "nanovna_dipstick_companion.bin"
)


def request(path, data=None, headers=None, timeout=12):
    req = urllib.request.Request(
        BASE_URL + path, data=data, headers=headers or {}
    )
    return urllib.request.urlopen(req, timeout=timeout)


def request_json(path, data=None, headers=None):
    with request(path, data, headers) as response:
        return json.load(response)


def login(username, password):
    body = json.dumps({"username": username, "password": password}).encode()
    result = request_json(
        "/api/v1/auth/login", body, {"Content-Type": "application/json"}
    )
    return result["token"]


def main():
    status = request_json("/api/v1/status")
    if status.get("target") != "esp32c5":
        raise RuntimeError("The reachable device is not an ESP32-C5")

    username = "dipstick"
    password = "dipstick"
    token = login(username, password)
    auth = {"Authorization": "Bearer " + token}
    before = request_json("/api/v1/board-info", headers=auth)
    if before.get("target") != "esp32c5" or before.get("flash_size") != 8 * 1024 * 1024:
        raise RuntimeError("Device target or flash profile does not match the C5 image")
    if before.get("running_partition") != before.get("boot_partition"):
        raise RuntimeError("Running and boot partitions differ; refusing OTA")

    ota_sizes = [
        item["size"]
        for item in before.get("partitions", [])
        if item.get("label") in ("ota_0", "ota_1")
    ]
    if len(ota_sizes) != 2 or min(ota_sizes) != 0x3E0000:
        raise RuntimeError("Device OTA partition layout is not the expected C5 profile")

    image = IMAGE_PATH.read_bytes()
    if not image or len(image) > min(ota_sizes):
        raise RuntimeError("Application image is empty or larger than the OTA slot")
    print(
        "Verified target, flash, and OTA slots; image size:",
        len(image),
        "bytes; running partition:",
        before["running_partition"],
    )

    with request(
        "/api/v1/ota",
        image,
        {
            "Authorization": "Bearer " + token,
            "Content-Type": "application/octet-stream",
        },
        timeout=120,
    ) as response:
        print("OTA response:", response.read().decode("utf-8", "replace"))

    deadline = time.monotonic() + 75
    while time.monotonic() < deadline:
        try:
            status = request_json("/api/v1/status")
            if status.get("target") == "esp32c5":
                break
        except (urllib.error.URLError, TimeoutError):
            pass
        time.sleep(2)
    else:
        raise RuntimeError("ESP32-C5 did not return after OTA restart")

    new_token = login(username, password)
    after = request_json(
        "/api/v1/board-info", headers={"Authorization": "Bearer " + new_token}
    )
    if (
        after.get("target") != "esp32c5"
        or after.get("flash_size") != 8 * 1024 * 1024
        or after.get("running_partition") == before.get("running_partition")
        or after.get("running_partition") != after.get("boot_partition")
    ):
        raise RuntimeError("Post-restart target or active OTA partition verification failed")
    print(
        "Verified after restart:",
        after["target"],
        after["firmware_version"],
        "running partition",
        after["running_partition"],
        "flash",
        after["flash_size"],
    )
    request("/api/v1/auth/logout", b"", {"Authorization": "Bearer " + new_token})


if __name__ == "__main__":
    main()