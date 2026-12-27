#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Render Mobius Shell resources twice and check the accepted alias and byte layout."""

import argparse
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "src/ports/aurora_desktop/glibc")]
from shell_assets import prepare, verify_resources
from xypm_format import load_json, require, sha_file
from xypm_sdk_profile import sdk_snapshot


def rejected(directory, artwork, why):
    try:
        verify_resources(directory, artwork)
    except ValueError as error:
        require(why in str(error), f"Unexpected resource failure: {error}")
        return
    raise AssertionError("Accepted invalid shell resources")


def check(python):
    qt = ROOT / "src/ports/qt6"
    shell = qt / "aurora/shell"
    version = load_json(qt / "source_lock.json")["version"]
    with TemporaryDirectory() as tmp:
        first, second = (Path(tmp) / name for name in ("first render", "second render"))
        inputs, receipt = prepare(shell, first, python, version)
        _, replay = prepare(shell, second, python, version)
        digest, files = sdk_snapshot(first)
        require(replay == receipt and sdk_snapshot(second) == (digest, files), "Shell artwork replay differs")
        require(all(path.is_relative_to(first) or path.is_relative_to(shell) for path in inputs)
                and shell / "shell.qrc" not in inputs
                and not any(path.is_relative_to(shell / "generated") for path in inputs),
                "Shell render depends on a generated source-tree artifact")
        require(receipt["resource_entries"] == receipt["icons"] + 3, "Missing shell configuration or wallpaper")
        artwork = load_json(first / "generated/artwork.json")
        require(artwork["Curvive.png"] == sha_file(shell / "artwork/Curvive.png"), "Wallpaper source differs")
        qrc = first / "shell.qrc"
        original = qrc.read_bytes()
        for change in ("duplicate", "escape"):
            tree = ElementTree.parse(qrc)
            group = tree.find("qresource")
            icon = group.find("file")
            if change == "duplicate":
                group.append(icon)
            else:
                icon.text = "../outside.argb"
            tree.write(qrc)
            rejected(first, artwork, "paths or aliases")
            qrc.write_bytes(original)
        rejected(first, artwork | {"Curvive.png": "0" * 64}, "artwork digests")
        next((first / "generated").glob("*.argb")).write_bytes(b"bad")
        rejected(first, artwork, "resource size")
        print(f"PASS {receipt['icons']} icons and {receipt['resource_entries']} aliases, "
              f"two identical renders, four negative checks, SHA-256 {digest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shell-python", type=Path, default=Path(sys.executable))
    check(parser.parse_args().shell_python)
