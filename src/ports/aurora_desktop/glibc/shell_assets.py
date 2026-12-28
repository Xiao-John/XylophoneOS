# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Render the shell's preserved artwork into this build's resource directory."""

from pathlib import Path
import shutil
import subprocess
from xml.etree import ElementTree

from xypm_format import load_json, require, sha_file
from xypm_sdk_profile import relative_file, sdk_snapshot


def verify_resources(directory, artwork):
    require(load_json(relative_file(directory, "generated/artwork.json")) == artwork,
            "Shell artwork digests differ from the selected sources")
    resources = {("/aurora", "wallpaper.bmp"): "generated/wallpaper.bmp",
                 ("/aurora", "setting/basicconfig.json"): "setting/basicconfig.json",
                 ("/mobius", "file-actions.json"): "file-actions.json"}
    for name in artwork:
        if name.endswith(".svg"):
            resources[("/aurora", name)] = "generated/" + name.replace("/", "_")[:-4] + ".argb"
    require(len(resources) > 3 and len(set(resources.values())) == len(resources),
            "Missing or colliding shell icon paths")
    tree = ElementTree.parse(relative_file(directory, "shell.qrc"))
    entries = [(group.get("prefix"), item.get("alias"), item.text)
               for group in tree.findall("qresource") for item in group.findall("file")]
    expected = [(prefix, name, path) for (prefix, name), path in resources.items()]
    require(len(entries) == len(expected) and set(entries) == set(expected),
            "Shell resource paths or aliases changed")
    for name in resources.values():
        size = relative_file(directory, name).stat().st_size
        require(size == 192 * 192 * 4 if name.endswith(".argb") else size > 0,
                "Invalid generated shell resource size: " + name)
    return len(entries)


def prepare(shell, directory, python, version):
    # Preserve a venv interpreter's own prefix when the executable is a link.
    python = Path(python).absolute()
    versions = subprocess.check_output(
        [python, "-I", "-B", "-c",
         "from PySide6 import __version__; from PySide6.QtCore import qVersion; print(__version__, qVersion())"],
        text=True).split()
    require(versions == [version, version], f"Shell resources require PySide6 and Qt {version}")
    artwork = {"Curvive.png": sha_file(relative_file(shell, "artwork/Curvive.png"))}
    for source in sorted((shell / "artwork/icon").rglob("*.svg")):
        name = source.relative_to(shell / "artwork").as_posix()
        artwork[name] = sha_file(relative_file(shell, "artwork/" + name))
    names = ["prepare_assets.py", "setting/basicconfig.json", "file-actions.json",
             *("artwork/" + name for name in artwork)]
    originals = {name: sha_file(relative_file(shell, name)) for name in names}
    directory.mkdir()
    for name in names:
        (directory / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(shell / name, directory / name)
    subprocess.run([python, "-I", "-B", "prepare_assets.py"], cwd=directory, check=True)
    entries = verify_resources(directory, artwork)
    generated = sdk_snapshot(directory)[1]
    require(all(generated[name] == digest == sha_file(shell / name) for name, digest in originals.items()),
            "Shell artwork or preparation inputs changed during generation")
    paths = [shell / name for name in names] + [directory / name for name in generated]
    return paths, {"python_sha256": sha_file(python), "pyside_version": versions[0],
                   "qt_version": versions[1], "icons": len(artwork) - 1, "resource_entries": entries}
