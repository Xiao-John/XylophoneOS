#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install and bind the three MU1 XPKs on a common xsh/Pumpkin FAT32 disk."""
import argparse
import hashlib
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from make_work_disk import create_fat32
from mobius_build_receipt import packaged_build_binding
from xypm_format import canonical, load_json, require, sha_file, verify_package
from xypm_image import Disk, load_db, transact, verify_files

PRODUCTS = {
    "xos.mobius": {"usr/bin/mobius.elf": "mobius.elf", "usr/bin/mobius-session.elf": "mobius_session.elf"},
    "xos.notes": {"usr/bin/notes.elf": "notes.elf"},
    "friends.qt_demo": {"usr/bin/qt_demo.elf": "qt_demo.elf"},
}


def verify_product_disk(disk, profile, packages, elfs):
    """Read each installed receipt and executable from the same offline disk."""
    require(set(packages) == set(PRODUCTS), "Missing MU1 product XPK")
    require(set(elfs) == {"/" + name for members in PRODUCTS.values() for name in members},
            "Wrong MU1 product ELF set")
    result = {"packages": {}, "elfs": {}}
    kits = set()
    with TemporaryDirectory(prefix="mu1_verify_") as temp, Disk(disk, temp, True) as fs:
        db = load_db(fs, profile, require_initialized=True)
        result["inventory"] = {"files": verify_files(fs, db)}
        for package_id, members in PRODUCTS.items():
            checked = verify_package(packages[package_id], profile)
            manifest = checked["manifest"]
            installed = db["packages"][package_id]
            require(manifest["id"] == package_id and installed["manifest"] == manifest
                    and installed["sha256"] == checked["sha256"], "Installed XPK differs: " + package_id)
            result["packages"][package_id] = checked["sha256"]
            receipt = load_json(fs.export("/" + manifest["build_receipt"]["path"]))
            require(receipt["sdk_manifest_sha256"] == profile["sdk_binding"]["sdk_manifest_sha256"]
                    and receipt["sdk_tree_sha256"] == profile["sdk_binding"]["sdk_tree_sha256"]
                    and receipt["profile_sha256"] == hashlib.sha256(canonical(profile)).hexdigest(),
                    "Installed product SDK/profile differs: " + package_id)
            executables = {f["path"]: f["sha256"] for f in manifest["files"] if f["role"] == "executable"}
            require(set(executables) == set(members) == set(receipt["elfs"]), "Unexpected installed ELF set")
            for name in members:
                path = "/" + name
                digest = sha_file(elfs[path])
                bound = receipt["elfs"][name]
                require(sha_file(fs.export(path)) == executables[name] == bound["elf_sha256"] == digest,
                        "Installed executable differs from receiver output: " + path)
                local_receipt = elfs[path].with_suffix(".receipt.json")
                linked = load_json(local_receipt)
                for key, value in packaged_build_binding(linked, sha_file(local_receipt)).items():
                    require(bound[key] == value, "Installed build recipe differs: " + path)
                if path == "/usr/bin/mobius-session.elf":
                    result["controller_pins"] = linked["session_image_sha256"]
                kits.add(bound["widgets_kit_manifest_sha256"])
                result["elfs"][path] = digest
    for app, path in {"desktop": "/usr/bin/mobius.elf", "notes": "/usr/bin/notes.elf",
                      "demo": "/usr/bin/qt_demo.elf"}.items():
        require(result["controller_pins"][app] == result["elfs"][path], "Installed image differs from pin: " + app)
    require(len(kits) == 1, "Installed applications use different Widgets kits")
    result["widgets_kit_sha256"] = kits.pop()
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("profile", "kit-manifest", "build", "mobius", "notes", "demo", "output"):
        p.add_argument("--" + name, required=True, type=Path)
    args = p.parse_args()
    profile = load_json(args.profile)
    packages = dict(zip(PRODUCTS, (args.mobius, args.notes, args.demo)))
    elfs = {"/" + name: args.build / filename for members in PRODUCTS.values()
            for name, filename in members.items()}
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    with TemporaryDirectory(prefix="staging_", dir=output) as temp:
        temp = Path(temp)
        disk = temp / "blank.img"
        create_fat32(disk, 512)
        for package_id, package in packages.items():
            candidate = temp / (package_id + ".img")
            transact(disk, candidate, profile, "install", package=package, expected_sha256=sha_file(package))
            disk = candidate
        report = verify_product_disk(disk, profile, packages, elfs)
        require(report["widgets_kit_sha256"] == sha_file(args.kit_manifest), "Unexpected kit manifest")
        report.update(disk_sha256=sha_file(disk), profile_sha256=sha_file(args.profile),
                      sdk_manifest_sha256=profile["sdk_binding"]["sdk_manifest_sha256"])
        disk.rename(output / "installed.img")
    (output / "report.json").write_bytes(canonical(report))
    print("PASS MU1 installed product disk:", report["disk_sha256"])


if __name__ == "__main__":
    main()
