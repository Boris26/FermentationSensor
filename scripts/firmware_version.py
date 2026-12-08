import os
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
