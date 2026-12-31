#!/usr/bin/env python3
"""Build a self-contained Pages site from published factory release assets."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

FACTORY_IMAGES = {
    "ESP32-C3": "dipstick-xiao-esp32c3-factory.bin",
    "ESP32-C5": "dipstick-xiao-esp32c5-factory.bin",
    "ESP32-C6": "dipstick-xiao-esp32c6-factory.bin",
    "ESP32-S3": "dipstick-xiao-esp32s3-factory.bin",
}


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def list_releases(repo):
    raw = subprocess.check_output(
        ["gh", "api", "--paginate", "--slurp", f"repos/{repo}/releases?per_page=100"],
        text=True,
    )
    return [release for page in json.loads(raw) for release in page]


def download_assets(repo, tag, assets, directory):
    command = ["gh", "release", "download", tag, "--repo", repo, "--dir", str(directory)]
    for name in assets:
        command += ["--pattern", name]
    subprocess.run(command, check=True)


def build_site(source, output, repo, ref, commit, releases, downloader=download_assets):
    if output.exists():
        raise ValueError(f"Output directory already exists: {output}")
    shutil.copytree(source, output)
    template = json.loads((output / "manifest.json").read_text(encoding="utf-8"))
    (output / "manifest.json").unlink()
    entries = []
    stable = sorted(
        (r for r in releases if not r["draft"] and not r["prerelease"]
         and re.fullmatch(r"v[0-9]+(?:\.[0-9]+)+", r["tag_name"])),
        key=lambda r: r["published_at"] or "",
        reverse=True,
    )
    for release in stable:
        tag = release["tag_name"]
        assets = {
            asset["name"]: asset for asset in release["assets"]
            if asset["name"] in FACTORY_IMAGES.values() and asset["state"] == "uploaded"
        }
        if not assets:
            continue
        directory = output / "releases" / tag
        directory.mkdir(parents=True)
        downloader(repo, tag, assets, directory)
        builds = []
        for chip, name in FACTORY_IMAGES.items():
            if name not in assets:
                continue
            asset = assets[name]
            path = directory / name
            if not path.is_file() or path.stat().st_size != asset["size"] or asset["size"] <= 0:
                raise ValueError(f"Missing, empty or truncated asset: {tag}/{name}")
            digest = asset.get("digest")
            if digest and digest.startswith("sha256:"):
                actual = hashlib.sha256(path.read_bytes()).hexdigest()
                if digest != "sha256:" + actual:
                    raise ValueError(f"Asset checksum mismatch: {tag}/{name}")
            builds.append({"chipFamily": chip, "parts": [{"path": name, "offset": 0}]})
        manifest = {
            **template,
            "version": tag,
            "release_url": release["html_url"],
            "builds": builds,
        }
        write_json(directory / "manifest.json", manifest)
        entries.append({"tag": tag, "manifest": f"releases/{tag}/manifest.json"})
    if not entries:
        raise ValueError("No published stable releases contain factory images")
    write_json(output / "releases.json", {
        "build": {"ref": ref, "commit": commit,
                  "built_at": datetime.now(timezone.utc).isoformat(timespec="seconds")},
        "bundled": False,
        "releases": entries,
    })
    print(f"WebFlasher: {len(entries)} releases, latest {entries[0]['tag']}, build {commit[:12]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--ref", required=True)
    parser.add_argument("--commit", required=True)
    args = parser.parse_args()
    build_site(Path("webflasher"), args.output, args.repo, args.ref, args.commit, list_releases(args.repo))


if __name__ == "__main__":
    main()
