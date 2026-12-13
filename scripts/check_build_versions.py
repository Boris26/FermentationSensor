"""Verify installed PlatformIO artifacts, including otherwise ignored build metadata.

Run after dependency resolution, before building. This is intentionally a read-only
check; it never installs, upgrades, deletes or changes the global PlatformIO cache.
"""

import argparse
import configparser
import json
import os
from pathlib import Path
import re
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "scripts/build-versions.json"


def verify_metadata(path, name, expected, errors):
    try:
        metadata = json.loads(path.read_text())
    except (OSError, ValueError) as error:
        errors.append(f"{name}: cannot read package metadata {path}: {error}")
        return
    actual = (metadata.get("name"), metadata.get("version"), metadata.get("spec", {}).get("owner"))
    wanted = (name, expected["version"], expected["owner"])
    if actual != wanted:
        errors.append(f"{name}: installed {actual!r}, expected {wanted!r}")


def check(core_dir, manifest, core_version=None):
    errors = []
    config = configparser.ConfigParser(interpolation=None)
    config.read(ROOT / "platformio.ini")
    section = config[f"env:{manifest['environment']}"]
    platform = manifest["platform"]
    expected_platform = f"{platform['owner']}/{platform['name']}@{platform['version']}"
    if section.get("platform") != expected_platform:
        errors.append(f"platformio.ini: platform must be {expected_platform}")
    for key, group in (("platform_packages", "platform_packages"), ("lib_deps", "libraries")):
        actual = set(section.get(key, "").split())
        expected = {f"{item['owner']}/{name}@{item['version']}" for name, item in manifest[group].items()}
        if actual != expected:
            errors.append(f"platformio.ini {key}: missing {sorted(expected - actual)}, unexpected {sorted(actual - expected)}")
    verify_metadata(core_dir / "platforms" / platform["name"] / ".piopm", platform["name"], platform, errors)
    for group in ("platform_packages", "core_packages"):
        for name, expected in manifest[group].items():
            verify_metadata(core_dir / "packages" / name / ".piopm", name, expected, errors)
    library_dir = ROOT / ".pio/libdeps" / manifest["environment"]
    for name, expected in manifest["libraries"].items():
        verify_metadata(library_dir / name / ".piopm", name, expected, errors)
    if core_version is None:
        try:
            version = subprocess.check_output(["pio", "--version"], text=True).strip()
            match = re.fullmatch(r"PlatformIO Core, version (.+)", version)
            core_version = match.group(1) if match is not None else version
        except (OSError, subprocess.SubprocessError) as error:
            errors.append(f"PlatformIO Core version check failed: {error}")
    if core_version is not None and core_version != manifest["platformio_core"]:
        errors.append(f"PlatformIO Core: {core_version!r}, expected {manifest['platformio_core']}")
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-dir", type=Path, default=Path(os.environ.get("PLATFORMIO_CORE_DIR", "~/.platformio")).expanduser())
    args = parser.parse_args()
    errors = check(args.core_dir, json.loads(MANIFEST.read_text()))
    if errors:
        print("Build version verification failed:", file=sys.stderr)
        for error in errors:
            print(f"- {error}", file=sys.stderr)
        return 1
    print("Build versions match platformio.ini and scripts/build-versions.json exactly.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
