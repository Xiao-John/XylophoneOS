#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the existing Mobius desktop and session with one verified glibc Widgets build."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[3]
QT = ROOT / "src/ports/qt6"
sys.path.insert(0, str(ROOT / "scripts"))

from build_glibc_program import sha, verify_elf
from glibc_g1_probe import clean_build_environment, tool_identity
from widgets_kit import MODULES, installed_build, installed_inputs, kit_paths, requires_target_receipt, verify_kit
from xypm_format import load_json
from xypm_sdk_profile import metadata_snapshot, verify_profile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("sdk-build", "sdk-profile", "output"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    for name in ("qt-build", "qt-prefix", "qt-source", "host-qt", "widgets-kit"):
        parser.add_argument(f"--{name}", type=Path)
    parser.add_argument("--build-mu1-apps", action="store_true",
                        help="build and pin Notes and the independent Aurora Qt demo from this Widgets kit")
    parser.add_argument("--build-shell", action="store_true",
                        help="build the independent Mobius desktop shell with the same Widgets kit")
    parser.add_argument("--resident-shell", action="store_true",
                        help="use the Dock shell as the pinned MU1 desktop with Notes and Qt Demo")
    parser.add_argument("--catalog-package", action="append", default=[], type=Path, metavar="XPK",
                        help="approve an installed application release for the resident shell (up to 16)")
    parser.add_argument("--session-clipboard", action="store_true",
                        help="share Ctrl+C and Ctrl+V text between the resident Qt applications")
    parser.add_argument("--session-appearance", action="store_true",
                        help="share the saved Midnight or Daybreak scheme with application windows")
    parser.add_argument("--pinyin-inputs", type=Path, metavar="DIR",
                        help="verified PinyinIME and Mobius Han resources for Notes and Qt Demo")
    parser.add_argument("--shell-python", type=Path, help="Python with the matching PySide6 for shell artwork")
    app_names = ("notes", "clarke", "studio", "demo")
    for name in app_names:
        parser.add_argument(f"--mu1-{name}", type=Path, metavar="ELF",
                            help=f"bind the installed {name} executable to this MU1 controller")
    parser.add_argument("--widgets-kit-sha256", help="expected manifest SHA-256 of the relocated Widgets kit")
    parser.add_argument("--jobs", type=int, default=3)
    args = parser.parse_args()
    if args.session_clipboard and not args.resident_shell:
        parser.error("--session-clipboard requires --resident-shell")
    if args.session_appearance and not args.resident_shell:
        parser.error("--session-appearance requires --resident-shell")
    if args.pinyin_inputs and not args.resident_shell:
        parser.error("--pinyin-inputs requires --resident-shell")
    if args.catalog_package and (not args.resident_shell or len(args.catalog_package) > 16):
        parser.error("--catalog-package requires --resident-shell and accepts up to 16 XPKs")
    selections = [path.resolve(strict=True) for path in args.catalog_package]
    if args.resident_shell:
        if args.build_shell:
            parser.error("--resident-shell and --build-shell select different desktop layouts")
        args.build_shell = args.build_mu1_apps = True
    app_inputs = {name: path.resolve(strict=True) for name in app_names
                  if (path := getattr(args, f"mu1_{name}")) is not None}
    if args.build_mu1_apps and ("notes" in app_inputs or "demo" in app_inputs or not args.widgets_kit):
        parser.error("--build-mu1-apps requires --widgets-kit and builds its own Notes and demo")
    if args.build_shell and not args.widgets_kit:
        parser.error("--build-shell requires --widgets-kit")
    if args.shell_python and not args.build_shell:
        parser.error("--shell-python requires --build-shell")
    original = (args.qt_build, args.qt_prefix, args.qt_source, args.host_qt)
    if args.widgets_kit is not None:
        if any(path is not None for path in original) or args.widgets_kit_sha256 is None:
            parser.error("Supply the Widgets kit and its manifest hash without separate Qt input paths")
    elif any(path is None for path in original) or args.widgets_kit_sha256 is not None:
        parser.error("Supply the Widgets kit or all four separate Qt input paths")
    sdk_build = args.sdk_build.resolve(strict=True)
    sdk = sdk_build / "sysroot"
    profile = load_json(args.sdk_profile)
    if requires_target_receipt(profile.get("id")) and args.widgets_kit is None:
        parser.error("This SDK requires a staged Widgets kit with a target build receipt")
    output = args.output.resolve()
    if args.jobs < 1 or args.sdk_build.is_symlink() or args.output.is_symlink() or output.exists():
        parser.error("Use a real SDK directory, a fresh output path and a positive job count")

    kit = args.widgets_kit.resolve(strict=True) if args.widgets_kit else None
    if kit is not None:
        prefix, host, font = kit_paths(kit)
        qt_input_paths = (kit,)
    else:
        qt_build, prefix, qt_source, host = (path.resolve(strict=True) for path in original)
        font = qt_source / "src/3rdparty/wasm/DejaVuSans.ttf"
        qt_input_paths = (qt_build, prefix, qt_source, host)
    if any(output.is_relative_to(path) for path in (sdk_build, PORT, *qt_input_paths)):
        parser.error("Put the build output outside the input trees")

    binding = verify_profile(profile, "glibc", sdk_build)
    if (not {"cxx_runtime", "threads"} <= set(profile["features"])
            or "usr/lib/libxos_terminal.a" not in profile["sdk_binding"]["link_artifacts"]):
        parser.error("The glibc profile must bind C++, threads and the XOS terminal runtime")
    sdk_manifest = sdk_build / "manifest.json"
    manifest, _ = metadata_snapshot(sdk_manifest, profile["sdk_binding"]["sdk_manifest_sha256"])
    tools = {name: tool_identity(f"x86_64-elf-{name}")
             for name in ("gcc", "g++", "as", "ld", "ar", "ranlib")}
    for name, tool in tools.items():
        if tool.get("sha256") != manifest["tools"][f"x86_64-elf-{name}"]["sha256"]:
            parser.error(f"x86_64-elf-{name} differs from the SDK build")

    kit_digest = None
    if kit is not None:
        kit_digest = verify_kit(kit, args.widgets_kit_sha256, sha(sdk_manifest), sha(args.sdk_profile),
                                profile_id=binding["profile_id"])
        qt_record = kit / "manifest.json"
        if args.build_shell and not load_json(qt_record).get("target_receipt_sha256"):
            parser.error("--build-shell requires a Widgets kit with a target receipt")
    else:
        qt_record = installed_build(qt_build, prefix, qt_source, sdk)
    qt_inputs = installed_inputs(prefix, host)
    expected = {name: path.resolve(strict=True) for name, path in qt_inputs.items()}
    env, _ = clean_build_environment(os.environ)
    for name in ("CMAKE_PREFIX_PATH", "Qt6_DIR", "Qt6_ROOT", "QT_ADDITIONAL_PACKAGES_PREFIX_PATH",
                 "QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH"):
        env.pop(name, None)
    env["LC_ALL"] = "C"
    version = load_json(QT / "source_lock.json")["version"]
    for name in ("moc", "rcc"):
        tool_version = subprocess.check_output([qt_inputs[name], "-v"], text=True,
                                               stderr=subprocess.STDOUT, env=env)
        if f"{name} {version}" not in tool_version.splitlines():
            parser.error(f"Host {name} must report version {version}")

    output.mkdir(parents=True)
    binutils = output / "binutils"
    binutils.mkdir()
    for name in ("as", "ld"):
        (binutils / name).symlink_to(tools[name]["path"])
    packages = prefix / "lib/cmake"
    includes = ";".join(profile["sdk_binding"]["cxx_runtime"]["include_directories"])
    qt_port_inputs = [QT / "glibc/glibc_toolchain.cmake", QT / "glibc/xos_qpa.cmake", QT / "cmake/Platform/XOS.cmake",
                      QT / "qpa/qxos.cpp", QT / "qpa/xos.json", QT / "source_lock.json",
                      *sorted((QT / "runtime").glob("*.[ch]*")),
                      *sorted((QT / "aurora").glob("*.[ch]*")),
                      *(QT / "aurora/assets" / name for name in ("aurora.bmp", "curvive_wallpaper.bmp"))]
    product_inputs = [PORT / "CMakeLists.txt", PORT / "widgets_kit.py", Path(__file__).resolve(),
                      PORT.parent / "main.cpp", PORT.parent / "session.cpp", PORT.parent / "session_pins.py",
                      ROOT / "src/user/loader/image_reader.hpp", ROOT / "src/user/loader/read_chunks.hpp",
                      *sorted(PORT.parent.glob("session_*.hpp")), *app_inputs.values()]
    if selections:
        from installed_apps import generate
        approved = output / "mobius_approved.hpp"
        pins = generate(profile, [(path, sha(path)) for path in selections], approved)
        product_inputs.extend([PORT / "installed_apps.py", PORT.parent / "session_catalog.cpp",
                               PORT.parent / "session_catalog_files.cpp", ROOT / "src/user/programs/xypm_native.hpp",
                               ROOT / "scripts/xypm_format.py", approved, *selections])
    if args.build_mu1_apps:
        product_inputs.extend([PORT / "mu1_app/CMakeLists.txt", QT / "editor/main.cpp",
                               *sorted((QT / "editor").glob("*.hpp")),
                               QT / "aurora/interactium_showcase.cpp", ROOT / "src/user/ssg/pipe_wire.hpp"])
    if args.pinyin_inputs:
        sys.path.insert(0, str(QT))
        from input_method.prepare_inputs import stage_inputs
        pinyin = output / "pinyin_inputs"
        product_inputs.extend(stage_inputs(args.pinyin_inputs.absolute(), pinyin))
    if args.build_shell:
        from shell_assets import prepare
        shell = QT / "aurora/shell"
        asset_paths, shell_receipt = prepare(shell, output / "shell_assets",
                                             args.shell_python or sys.executable, version)
        product_inputs.extend([PORT / "shell/CMakeLists.txt", PORT / "shell_assets.py", QT / "editor/safe_file.hpp",
                               *sorted(shell.glob("*.h")), *sorted(p for p in shell.glob("*.cpp")
                                                                  if not p.name.endswith("_test.cpp")),
                               *asset_paths])
    xos_headers = [path for directory in (ROOT / "src/shared/include", ROOT / "src/user/include")
                   for path in sorted(directory.rglob("*")) if path.suffix in (".h", ".hpp")]
    paths = [sdk_manifest, args.sdk_profile.resolve(), qt_record, font,
             *product_inputs, *qt_port_inputs, *xos_headers, *qt_inputs.values()]
    digests = {str(path): sha(path) for path in paths}
    if selections and [digests[str(path)] for path in selections] != pins:
        raise RuntimeError("Catalogue packages changed during selection")
    configure = ["cmake", "-S", str(PORT), "-B", str(output), "-G", "Ninja",
                 "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF",
                 "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF",
                 f"-DCMAKE_TOOLCHAIN_FILE={packages / 'Qt6/qt.toolchain.cmake'}",
                 f"-DQT_CHAINLOAD_TOOLCHAIN_FILE={QT / 'glibc/glibc_toolchain.cmake'}",
                 f"-DXOS_QT_PREFIX={prefix}", f"-DXOS_MOBIUS_FONT={font}", f"-DQT_HOST_PATH={host}",
                 f"-DXOS_GLIBC_SDK={sdk}", f"-DXOS_GLIBC_TOOLS={binutils}",
                 f"-DXOS_SOURCE_ROOT={ROOT}", f"-DXOS_GLIBC_CXX_INCLUDES={includes}",
                 f"-DXOS_GLIBC_CC={tools['gcc']['path']}", f"-DXOS_GLIBC_CXX={tools['g++']['path']}",
                 f"-DXOS_GLIBC_AR={tools['ar']['path']}", f"-DXOS_GLIBC_RANLIB={tools['ranlib']['path']}"]
    if args.build_mu1_apps:
        configure.append("-DXOS_BUILD_MU1_APPS=ON")
    if args.build_shell:
        configure.append("-DXOS_BUILD_MOBIUS_SHELL=ON")
    if args.resident_shell:
        configure.append("-DXOS_RESIDENT_SHELL=ON")
    if selections:
        configure.append("-DXOS_INSTALLED_CATALOG=ON")
    if args.session_clipboard:
        configure.append("-DXOS_SESSION_CLIPBOARD=ON")
    if args.session_appearance:
        configure.append("-DXOS_SESSION_APPEARANCE=ON")
    if args.pinyin_inputs:
        configure.append(f"-DXOS_PINYIN_INPUTS={pinyin}")
    configure.extend(f"-DXOS_MU1_{name.upper()}={path}" for name, path in app_inputs.items())
    configure.extend(f"-D{name}_DIR:PATH={packages / name}"
                     for name in ("Qt6", *(f"Qt6{module}" for module in MODULES)))
    subprocess.run(configure, env=env, check=True)
    lines = (output / "qt_inputs.txt").read_text().splitlines()
    selected = {name: Path(path).resolve(strict=True) for name, path in (line.split("=", 1) for line in lines)}
    if selected != expected:
        raise RuntimeError("Mobius selected Qt libraries or generators outside the matched Widgets kit")
    loader_sources = [Path(path) for path in (output / "loader_sources.txt").read_text().split(";")]
    paths.extend(loader_sources)
    digests.update({str(path): sha(path) for path in loader_sources})
    build = ["cmake", "--build", str(output), "--parallel", str(args.jobs)]
    subprocess.run(build, env=env, check=True)
    if ({str(path): sha(path) for path in paths} != digests
            or any(path.resolve(strict=True) != expected[name] for name, path in qt_inputs.items())
            or verify_profile(load_json(args.sdk_profile), "glibc", sdk_build) != binding
            or any(sha(Path(tool["path"])) != tool["sha256"] for tool in tools.values())):
        raise RuntimeError("Mobius build inputs changed during compilation")
    if kit is not None:
        verify_kit(kit, kit_digest, sha(sdk_manifest), sha(args.sdk_profile), profile_id=binding["profile_id"])

    products = ["mobius", "mobius_session"]
    if args.build_mu1_apps:
        products.extend(["notes", "qt_demo"])
    pinned = {"desktop": output / "mobius.elf", **app_inputs}
    if args.build_mu1_apps:
        pinned.update(notes=output / "notes.elf", demo=output / "qt_demo.elf")
    if args.build_shell and not args.resident_shell:
        products.append("mobius_shell")
    for name in products:
        elf = output / f"{name}.elf"
        receipt = {"elf_sha256": sha(elf), "program_headers": verify_elf(elf),
                   "commands": [configure, build], "inputs": digests,
                   "sdk_manifest_sha256": sha(sdk_manifest), "sdk_tree_sha256": binding["sdk_tree_sha256"],
                   "target_tools": {name: tool["sha256"] for name, tool in tools.items()},
                   "guest_qualification": "not_run"}
        if name == "mobius_shell" or (name == "mobius" and args.resident_shell):
            receipt["shell_assets"] = shell_receipt
        if name == "mobius_session":
            receipt["session_image_sha256"] = {app: sha(path) for app, path in pinned.items()}
            receipt["session_pins_header_sha256"] = sha(output / "mobius_session_pins.hpp")
        if kit_digest is not None:
            receipt["widgets_kit_manifest_sha256"] = kit_digest
        if selections:
            receipt["catalog_packages"] = pins
        if requires_target_receipt(binding["profile_id"]):
            receipt["relocation_paths"] = {
                "source": str(ROOT), "build": str(output), "sdk": str(sdk_build),
                "profile": str(args.sdk_profile.resolve()), "widgets": str(kit),
                **{name: tools[name]["path"] for name in ("gcc", "g++", "ar", "ranlib")},
            }
            for app, path in app_inputs.items():
                if str(path) not in receipt["relocation_paths"].values():
                    receipt["relocation_paths"][f"mu1_{app}"] = str(path)
            for index, path in enumerate(selections):
                receipt["relocation_paths"][f"catalog_{index}"] = str(path)
        elf.with_suffix(".receipt.json").write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n")
        print(elf)


if __name__ == "__main__":
    main()
