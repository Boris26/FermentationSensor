"""Stop firmware builds whose resolved artifacts differ from the tested pins."""

import importlib.util
import json
from pathlib import Path

Import("env")

# PlatformIO resolves environment dependencies before launching a normal SCons
# build. A clean target runs before installation and must remain usable even if
# the installed toolchain is missing or wrong.
if not env.IsCleanTarget():
    from platformio import __version__ as core_version

    project_dir = Path(env.subst("$PROJECT_DIR"))
    spec = importlib.util.spec_from_file_location(
        "fermentation_build_versions", project_dir / "scripts/check_build_versions.py"
    )
    checker = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(checker)
    errors = checker.check(
        Path(env.subst("$PROJECT_CORE_DIR")),
        json.loads(checker.MANIFEST.read_text()),
        core_version=core_version,
    )
    if errors:
        print("Build version verification failed:")
        for error in errors:
            print(f"- {error}")
        env.Exit(1)
    print("Build versions match the tested artifact manifest.")
