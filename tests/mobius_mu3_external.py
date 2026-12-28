#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build two releases of a standalone Qt Widgets project outside the checkout."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
QT = ROOT / "src/ports/qt6"
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "src/ports/aurora_desktop/glibc")]
from glibc_g1_probe import clean_build_environment, tool_identity
from widgets_kit import MODULES, kit_paths, verify_kit
from xos_app import sdk_notices
from xypm_format import canonical, check_profile, load_json, pack_package, require, sha_file
from xypm_sdk_profile import verify_profile

APP_ID = "friends.palette"
PROGRAM = "usr/bin/palette.elf"
ASSETS = "usr/share/" + APP_ID
PROJECT = ROOT / "tests/fixtures/mobius_installed_app"


def pack(folder, output, sdk, profile, revision, kit_digest, recipe):
    stage = folder / "stage"
    target = stage / PROGRAM
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(folder / "build" / f"palette_{revision}.elf", target)
    assets = stage / ASSETS
    assets.mkdir(parents=True, exist_ok=True)
    collection, rgb = (("Sea glass", (15, 118, 110)), ("Night sky", (76, 67, 163)))[revision - 1]
    descriptor = {"version": 1, "id": APP_ID, "name": "Palette", "executable": PROGRAM,
                  "argv": ["--collection", collection, "$HOME; *"], "icon": ASSETS + "/mobius.rgba"}
    (assets / "mobius.json").write_bytes(canonical(descriptor))
    # Three bands, with a white swatch on the right. No decoder or file URL is needed.
    (assets / "mobius.rgba").write_bytes(b"".join(
        bytes((244, 247, 255, 255) if 21 <= x < 26 and 6 <= y < 26 else
              tuple(c + (y // 11) * 32 for c in rgb) + (255,))
        for y in range(32) for x in range(32)))
    receipt = {"elf_sha256": sha_file(target), "widgets_manifest_sha256": kit_digest,
               "source": recipe, "profile_sha256": sha_file(profile), "revision": revision}
    (assets / "receipt.json").write_bytes(canonical(receipt))
    selected = load_json(profile)
    notices = {"LICENSE": ROOT / "LICENSE", "NOTICE": ROOT / "NOTICE",
               "Qt-redistribution.json": QT / "redistribution_manifest.json",
               "Qt-MODIFICATIONS.md": QT / "patches/MODIFICATIONS.md",
               **{"sdk/" + name: path for path, name in sdk_notices(sdk, selected, "cpp")}}
    for item in load_json(QT / "redistribution_manifest.json")["license_texts"]:
        source = ROOT / item["path"]
        notices["qt/" + source.name] = source
    gui = QT / "licenses/gui"
    notices.update({"qt/gui/" + path.relative_to(gui).as_posix(): path
                    for path in sorted(gui.rglob("*")) if path.is_file()})
    licenses = []
    for name, source in notices.items():
        destination = stage / "usr/share/licenses" / APP_ID / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, destination)
        licenses.append(destination.relative_to(stage).as_posix())
    files = [{"path": path.relative_to(stage).as_posix(), "size": path.stat().st_size,
              "sha256": sha_file(path), "type": "file", "role": "executable" if path == target else "data"}
             for path in sorted(stage.rglob("*")) if path.is_file()]
    manifest = {"format_version": 1, "id": APP_ID, "upstream_version": "1.0", "revision": revision,
                "target_profile": selected["id"], "runtime_dependencies": [], "files": files,
                "required_features": ["cxx_runtime", "file_io", "heap", "static_tls", "stdio", "threads"],
                "licenses": licenses, "source": "Standalone Palette Qt application, MU3 qualification",
                "build_receipt": {"path": ASSETS + "/receipt.json", "sha256": sha_file(assets / "receipt.json")}}
    check_profile(manifest, selected)
    return pack_package(stage, manifest, output / f"palette_{revision}.xpk")["sha256"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("sdk", "profile", "widgets-kit", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--widgets-kit-sha256", required=True)
    args = parser.parse_args()
    sdk, profile, kit = (p.resolve(strict=True) for p in (args.sdk, args.profile, args.widgets_kit))
    selected = load_json(profile)
    binding = verify_profile(selected, "glibc", sdk)
    sdk_digest = sha_file(sdk / "manifest.json")
    profile_digest = sha_file(profile)
    kit_digest = verify_kit(kit, args.widgets_kit_sha256, sdk_digest, profile_digest, profile_id=selected["id"])
    tools = {name: tool_identity("x86_64-elf-" + name) for name in ("gcc", "g++", "ar", "ranlib", "as", "ld")}
    trusted = load_json(sdk / "manifest.json")["tools"]
    for name, tool in tools.items():
        require(tool["sha256"] == trusted["x86_64-elf-" + name]["sha256"], "Target compiler differs")
    prefix, host, font = kit_paths(kit)
    packages = prefix / "lib/cmake"
    env, _ = clean_build_environment(os.environ)
    for name in ("CMAKE_PREFIX_PATH", "Qt6_DIR", "Qt6_ROOT", "QT_ADDITIONAL_PACKAGES_PREFIX_PATH",
                 "QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH"):
        env.pop(name, None)
    args.output.mkdir(parents=True)
    with TemporaryDirectory(prefix="external_palette_") as temporary:
        folder = Path(temporary).resolve()
        require(not folder.is_relative_to(ROOT), "Select an external temporary directory")
        project, build, binutils = folder / "source", folder / "build", folder / "tools"
        shutil.copytree(PROJECT, project)
        binutils.mkdir()
        for name in ("as", "ld"):
            (binutils / name).symlink_to(tools[name]["path"])
        sources = [*sorted(project.glob("*")), QT / "aurora/resident_window.hpp", QT / "qpa/qxos.cpp",
                   QT / "qpa/xos.json", QT / "glibc/xos_qpa.cmake", QT / "glibc/glibc_toolchain.cmake",
                   QT / "cmake/Platform/XOS.cmake", *sorted((QT / "runtime").glob("*.[ch]*"))]
        def snapshot():
            return {(p.relative_to(ROOT).as_posix() if p.is_relative_to(ROOT) else p.name): sha_file(p)
                    for p in sources}
        recipe = snapshot()
        includes = ";".join(selected["sdk_binding"]["cxx_runtime"]["include_directories"])
        configure = ["cmake", "-S", project, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                     "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF", "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF",
                     f"-DCMAKE_TOOLCHAIN_FILE={packages / 'Qt6/qt.toolchain.cmake'}",
                     f"-DQT_CHAINLOAD_TOOLCHAIN_FILE={QT / 'glibc/glibc_toolchain.cmake'}",
                     f"-DQT_HOST_PATH={host}", f"-DXOS_MOBIUS_FONT={font}", f"-DXOS_SOURCE_ROOT={ROOT}",
                     f"-DXOS_GLIBC_SDK={sdk / 'sysroot'}", f"-DXOS_GLIBC_TOOLS={binutils}",
                     f"-DXOS_GLIBC_CXX_INCLUDES={includes}",
                     *(f"-DXOS_GLIBC_{key}={tools[name]['path']}" for key, name in
                       (("CC", "gcc"), ("CXX", "g++"), ("AR", "ar"), ("RANLIB", "ranlib"))),
                     *(f"-D{name}_DIR:PATH={packages / name}" for name in ("Qt6", *("Qt6" + m for m in MODULES)))]
        subprocess.run(configure, env=env, check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", "3"], env=env, check=True)
        require(snapshot() == recipe and sha_file(profile) == profile_digest and
                verify_profile(load_json(profile), "glibc", sdk) == binding and
                all(sha_file(Path(t["path"])) == t["sha256"] for t in tools.values()),
                "External project inputs changed")
        verify_kit(kit, kit_digest, sdk_digest, profile_digest, profile_id=selected["id"])
        for revision in (1, 2):
            print("Palette", revision, pack(folder, args.output, sdk, profile, revision, kit_digest, recipe))
            shutil.rmtree(folder / "stage")


if __name__ == "__main__":
    main()
