#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Stage and verify the same-SDK Qt Widgets inputs for a Mobius receiver."""

import argparse
import json
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[3]
QT = ROOT / "src/ports/qt6"
sys.path[:0] = [str(ROOT / "scripts"), str(QT / "quick")]

from build_app import extract_font, sha
from glibc_g1_probe import tool_identity
from quick_kit import WIDGETS_GENERATORS, relocate_host_tools, standalone_widgets_platform
from xypm_format import canonical, load_json, require
from xypm_sdk_profile import metadata_snapshot, relative_file, sdk_snapshot, verify_profile

MODULES = ("Core", "Gui", "Widgets", "BundledFreetype", "BundledHarfbuzz", "BundledPcre2", "BundledZLIB")
TOOLS = ("moc", "rcc")
UNIFIED_V2 = "xos-x86_64-glibc-unified-cxx-v2"
TARGET_RECEIPT = "target_receipt.json"
GLIBC_TOOLCHAIN = "src/ports/qt6/glibc/glibc_toolchain.cmake"


def requires_target_receipt(profile_id):
    return profile_id == UNIFIED_V2 or (profile_id or "").startswith("xos-x86_64-glibc-host-")


def installed_inputs(prefix, host):
    inputs = {module: prefix / "lib" / f"libQt6{module}.a" for module in MODULES}
    return inputs | {name: host / "libexec" / name for name in TOOLS}


def installed_build(build, prefix, source, sdk):
    cache_path = build / "CMakeCache.txt"
    cache = dict(line.split("=", 1) for line in cache_path.read_text().splitlines()
                 if line and not line.startswith(("#", "//")) and "=" in line)
    require(cache.get("FEATURE_widgets:BOOL") == "ON"
            and cache.get("CMAKE_HOME_DIRECTORY:INTERNAL") == str(source)
            and cache.get("XOS_GLIBC_SDK:UNINITIALIZED") == str(sdk)
            and cache.get("CMAKE_INSTALL_PREFIX:PATH") == str(prefix),
            "Qt Widgets configuration must match the source, installed prefix and glibc sysroot")
    for name in MODULES:
        installed = prefix / "lib" / f"libQt6{name}.a"
        require(sha(installed) == sha(build / "lib" / installed.name),
                f"Installed archive differs from the matching Qt Widgets build: {name}")
    return cache_path


def kit_paths(kit):
    return kit / "target", kit / "host_qt", kit / "DejaVuSans.ttf"


def fingerprint(kit, *, target_receipt=False):
    prefix, host, font = kit_paths(kit)
    relative_file(kit, font.name)
    inputs = installed_inputs(prefix, host)
    if target_receipt:
        inputs["uic"] = relative_file(host, "libexec/uic")
    return {"target_tree_sha256": sdk_snapshot(prefix)[0],
            "host_tree_sha256": sdk_snapshot(host)[0], "font_sha256": sha(font),
            "notices_tree_sha256": sdk_snapshot(kit / "notices")[0],
            "qt_inputs": {name: sha(path) for name, path in inputs.items()}}


def verify_target_receipt(path, manifest, expected=None, *, host=None):
    receipt, digest = metadata_snapshot(path, expected)
    files = manifest["files"]
    require(receipt.get("status") == "static_qt_widgets_target_installed"
            and receipt.get("qtbase_features") == {"widgets": "ON", "filedialog": "OFF"},
            "Expected a QtBase build receipt for the Widgets configuration")
    require(receipt.get("qt_version") == manifest["qt_version"]
            and receipt.get("sources", {}).get("qtbase") == manifest["qtbase_archive_sha256"]
            and receipt.get("qtbase_prepared_tree_sha256") == manifest["qtbase_prepared_tree_sha256"]
            and receipt.get("qt_build_cache_sha256") == manifest["qt_build_cache_sha256"]
            and receipt.get("sdk_manifest_sha256") == manifest["sdk_manifest_sha256"]
            and receipt.get("sdk_profile_file_sha256") == manifest["sdk_profile_file_sha256"]
            and receipt.get("cross_tools") == manifest["target_tools"]
            and receipt.get("target_tree_sha256") == files["target_tree_sha256"]
            and all(receipt.get("native_generators", {}).get(name) == files["qt_inputs"][name]
                    for name in WIDGETS_GENERATORS),
            "Qt Widgets target or SDK inputs differ from the build receipt")
    # SDK and library hashes alone cannot establish which dirent definition
    # QtCore saw. The target and its consumers must use the same header order.
    recipes = receipt.get("recipes")
    require(isinstance(recipes, dict) and recipes.get(GLIBC_TOOLCHAIN) == sha(ROOT / GLIBC_TOOLCHAIN),
            "Widgets target uses a different glibc toolchain. Rebuild QtBase and restage the Widgets kit")
    if "host_qt_tree_sha256" in receipt or "host_platform" in receipt:
        require(host is not None and receipt.get("host_platform") == standalone_widgets_platform(host)
                and "host_qt_tree_sha256" in receipt
                and receipt["host_qt_tree_sha256"] == manifest.get("original_host_tree_sha256"),
                "Widgets target used different standalone host tools")
    return digest


def verify_kit(kit, expected, sdk_manifest_sha256, profile_sha256, *, profile_id=None):
    manifest, digest = metadata_snapshot(relative_file(kit, "manifest.json"), expected)
    require(manifest.get("format_version") == 1 and manifest.get("kind") == "mobius_widgets",
            "Expected a Mobius Widgets kit manifest")
    require(manifest.get("sdk_manifest_sha256") == sdk_manifest_sha256
            and manifest.get("sdk_profile_file_sha256") == profile_sha256,
            "Widgets kit belongs to a different glibc SDK or profile")
    lock = load_json(QT / "source_lock.json")
    require(manifest.get("qt_version") == lock["version"]
            and manifest.get("qtbase_archive_sha256") == lock["sha256"],
            "Widgets kit names a different QtBase release")
    target_receipt = manifest.get("target_receipt_sha256")
    require(target_receipt is not None or not requires_target_receipt(profile_id),
            "This Widgets profile requires the installed target build receipt")
    require(manifest["files"] == fingerprint(kit, target_receipt=target_receipt is not None),
            "Widgets kit files differ from the manifest")
    if target_receipt is not None:
        verify_target_receipt(relative_file(kit, TARGET_RECEIPT), manifest, target_receipt, host=kit / "host_qt")
    return digest


def stage_notices(output):
    output.mkdir()
    qt_manifest = QT / "redistribution_manifest.json"
    for source in (QT / "source_lock.json", qt_manifest, QT / "patches/MODIFICATIONS.md"):
        shutil.copyfile(source, output / source.name)
    for entry in load_json(qt_manifest)["license_texts"]:
        source = relative_file(ROOT, entry["path"])
        require(sha(source) == entry["sha256"], f"Qt licence text changed: {source.name}")
        shutil.copyfile(source, output / source.name)
    shutil.copytree(QT / "licenses/gui", output / "gui")


def stage(args):
    sdk, build, prefix, source, host = (
        path.resolve(strict=True) for path in
        (args.sdk_build, args.qt_build, args.qt_prefix, args.qt_source, args.host_qt))
    output = args.output.absolute()
    require(not output.exists() and not output.is_symlink()
            and not any(output.resolve().is_relative_to(path) for path in (sdk, build, prefix, source, host)),
            "Use a new Widgets kit directory outside its inputs")
    profile = load_json(args.sdk_profile)
    binding = verify_profile(profile, "glibc", sdk)
    require(args.target_receipt is not None or not requires_target_receipt(binding["profile_id"]),
            "Provide --target-receipt for this Widgets profile")
    sdk_digest = profile["sdk_binding"]["sdk_manifest_sha256"]
    profile_digest = sha(args.sdk_profile)
    sdk_manifest, _ = metadata_snapshot(sdk / "manifest.json", sdk_digest)
    tools = {name: tool_identity(f"x86_64-elf-{name}").get("sha256")
             for name in ("gcc", "g++", "as", "ld", "ar", "ranlib")}
    require(all(digest == sdk_manifest["tools"][f"x86_64-elf-{name}"]["sha256"]
                for name, digest in tools.items()), "Target tools differ from the glibc SDK")
    cache = installed_build(build, prefix, source, sdk / "sysroot")
    cache_digest = sha(cache)
    source_digest = sdk_snapshot(source)[0]
    target_digest, host_digest = sdk_snapshot(prefix)[0], sdk_snapshot(host)[0]
    lock = load_json(QT / "source_lock.json")
    manifest = {
        "format_version": 1,
        "kind": "mobius_widgets",
        "qt_version": lock["version"],
        "qtbase_archive_sha256": lock["sha256"],
        "qtbase_prepared_tree_sha256": source_digest,
        "qt_build_cache_sha256": cache_digest,
        "original_host_tree_sha256": host_digest,
        "sdk_manifest_sha256": sdk_digest,
        "sdk_profile_file_sha256": profile_digest,
        "target_tools": tools,
    }
    if args.target_receipt is not None:
        manifest["files"] = {"target_tree_sha256": target_digest,
                             "qt_inputs": {name: sha(relative_file(host, f"libexec/{name}"))
                                           for name in WIDGETS_GENERATORS}}
        manifest["target_receipt_sha256"] = verify_target_receipt(args.target_receipt, manifest, host=host)
    font = relative_file(source, "src/3rdparty/wasm/DejaVuSans.ttf")
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix=f".{output.name}-", dir=output.parent) as temporary:
        staged = Path(temporary) / output.name
        staged.mkdir()
        target_copy, host_copy, font_copy = kit_paths(staged)
        archive_digest = extract_font(args.qtbase, font_copy)
        require(archive_digest == lock["sha256"] and sha(font_copy) == sha(font),
                "Widgets build used a different QtBase source archive or font")
        shutil.copytree(prefix, target_copy)
        shutil.copytree(host, host_copy)
        require(sdk_snapshot(host_copy)[0] == host_digest, "Host Qt tools changed during staging")
        relocate_host_tools(host_copy, ("Qt6WidgetsTools",))
        stage_notices(staged / "notices")
        files = fingerprint(staged, target_receipt=args.target_receipt is not None)
        require(files["target_tree_sha256"] == sdk_snapshot(prefix)[0] == target_digest
                and sdk_snapshot(host)[0] == host_digest
                and sdk_snapshot(source)[0] == source_digest and sha(cache) == cache_digest
                and verify_profile(load_json(args.sdk_profile), "glibc", sdk) == binding
                and sha(args.sdk_profile) == profile_digest,
                "Widgets build or SDK inputs changed during staging")
        manifest["files"] = files
        if args.target_receipt is not None:
            shutil.copyfile(args.target_receipt, staged / TARGET_RECEIPT)
            verify_target_receipt(staged / TARGET_RECEIPT, manifest, manifest["target_receipt_sha256"],
                                  host=host_copy)
        (staged / "manifest.json").write_bytes(canonical(manifest))
        digest = sha(staged / "manifest.json")
        staged.rename(output)
    print(json.dumps({"widgets_kit_manifest_sha256": digest, "sdk_manifest_sha256": sdk_digest}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("sdk-build", "sdk-profile", "qt-build", "qt-prefix", "qt-source", "host-qt", "qtbase", "output"):
        parser.add_argument(f"--{option}", type=Path, required=True)
    parser.add_argument("--target-receipt", type=Path)
    stage(parser.parse_args())


if __name__ == "__main__":
    main()
