import json
from pathlib import Path
import re
import subprocess

Import("env")


def git_output(*args):
    return subprocess.check_output(
        ["git", *args],
        cwd=env.subst("$PROJECT_DIR"),
        stderr=subprocess.DEVNULL,
        text=True,
    ).strip()


def firmware_version():
    try:
        tags = git_output("tag", "--list")
        if not tags:
            return "0.0.0"

        described = git_output("describe", "--tags", "--long", "--dirty")
        match = re.match(r"^(.+)-([0-9]+)-g([0-9a-f]+)(-dirty)?$", described)
        if not match:
            return described or "0.0.0"

        tag, commits, short_hash, dirty = match.groups()
        if int(commits) == 0:
            return tag + (dirty or "")
        return f"{tag}-{commits}-g{short_hash}{dirty or ''}"
    except (subprocess.SubprocessError, OSError):
        return "0.0.0"


version = firmware_version()
print("FermentationSensor firmware version: " + version)
env.Append(CPPDEFINES=[("FIRMWARE_VERSION", env.StringifyMacro(version))])


def build_identity():
    try:
        commit = git_output("rev-parse", "HEAD")
        dirty = "true" if git_output("status", "--porcelain", "--untracked-files=normal") else "false"
    except (subprocess.SubprocessError, OSError):
        commit, dirty = "unknown", "unknown"
    framework = Path(env.PioPlatform().get_package_dir("framework-arduinoespressif32"))
    package = json.loads((framework / "package.json").read_text())["version"]
    def version_from_header(relative, prefix):
        text = (framework / relative).read_text()
        return ".".join(re.search(r"#define\s+" + prefix + "_VERSION_" + part + r"\s+(\d+)", text).group(1)
                        for part in ("MAJOR", "MINOR", "PATCH"))
    return {
        "BUILD_GIT_COMMIT": commit,
        "BUILD_GIT_DIRTY": dirty,
        "BUILD_FRAMEWORK_PACKAGE": package,
        "BUILD_ARDUINO_VERSION": version_from_header("cores/esp32/esp_arduino_version.h", "ESP_ARDUINO"),
        "BUILD_IDF_VERSION": version_from_header("tools/sdk/esp32s3/include/esp_common/include/esp_idf_version.h", "ESP_IDF"),
    }


identity = build_identity()
print("FermentationSensor build: " + " ".join(key + "=" + value for key, value in identity.items()))
env.Append(CPPDEFINES=[(key, env.StringifyMacro(value)) for key, value in identity.items()])
