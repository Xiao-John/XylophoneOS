#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Stage the static macOS arm64 QtBase tools used by the Widgets cross build."""

import argparse
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory

from quick_kit import QT_ROOT, WIDGETS_GENERATORS, relocate_host_tools, standalone_widgets_platform
from xypm_format import load_json, require
from xypm_sdk_profile import relative_file, sdk_snapshot

PACKAGES = ("Qt6CoreTools", "Qt6GuiTools", "Qt6WidgetsTools")
PROGRAMS = {
    "bin": ("qtpaths", "androiddeployqt", "androidtestrunner", "macdeployqt", "qmake"),
    "libexec": (*WIDGETS_GENERATORS, "syncqt", "tracepointgen", "tracegen", "cmake_automoc_parser",
                "qlalr", "qvkgen"),
}


def stage(build, output):
    build = build.resolve(strict=True)
    output = output.absolute()
    require(not output.exists() and not output.is_symlink() and not output.resolve().is_relative_to(build),
            "Use a new host tools directory outside the Qt build")
    version = load_json(QT_ROOT / "source_lock.json")["version"]
    cache = set(relative_file(build, "CMakeCache.txt").read_text().splitlines())
    require({"BUILD_SHARED_LIBS:BOOL=OFF", "CMAKE_BUILD_TYPE:STRING=Release",
             "CMAKE_OSX_ARCHITECTURES:STRING=arm64", f"CMAKE_PROJECT_VERSION:STATIC={version}"} <= cache,
            "Expected a static arm64 QtBase Release build from the locked version")
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=f".{output.name}-", dir=output.parent) as tmp:
        prefix = Path(tmp) / "host_qt"
        for folder, programs in PROGRAMS.items():
            (prefix / folder).mkdir(parents=True)
            for tool in programs:
                shutil.copy2(relative_file(build, f"{folder}/{tool}"), prefix / folder / tool)
        for package in ("Qt6HostInfo", *PACKAGES):
            subdir = Path("lib/cmake") / package
            shutil.copytree(build / subdir, prefix / subdir, symlinks=True)
        sdk_snapshot(prefix)
        relocate_host_tools(prefix, PACKAGES)
        require(standalone_widgets_platform(prefix) == "darwin-arm64", "Expected an arm64 macOS builder")
        for name in WIDGETS_GENERATORS:
            reported = subprocess.check_output([prefix / "libexec" / name, "-v"],
                                               text=True, stderr=subprocess.STDOUT)
            require(f"{name} {version}" in reported.splitlines(), f"Unexpected Qt version for {name}")
        digest = sdk_snapshot(prefix)[0]
        prefix.rename(output)
    return digest


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qt-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    print(stage(args.qt_build, args.output))
