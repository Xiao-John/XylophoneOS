#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Export one verified FAT32 candidate for a complete MU1 package change."""
import argparse
import hashlib
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from make_work_disk import create_fat32
from mobius_build_receipt import packaged_build_binding
from xypm_format import canonical, load_json, require, sha_file, verify_package
from xypm_image import (Disk, load_db, regular_image, require_recovered, transact, validate_dependencies,
                        verify_files)
from xypm_sdk_profile import metadata_snapshot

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
        require_recovered(fs)
        db = load_db(fs, profile, require_initialized=True)
        require(PRODUCTS.keys() <= db["packages"].keys(), "Missing installed MU1 product")
        validate_dependencies(db)
        result["inventory"] = {"files": verify_files(fs, db)}
        for package_id, members in PRODUCTS.items():
            checked = verify_package(packages[package_id], profile)
            manifest = checked["manifest"]
            installed = db["packages"][package_id]
            require(manifest["id"] == package_id and installed["manifest"] == manifest
                    and installed["sha256"] == checked["sha256"], "Installed XPK differs: " + package_id)
            result["packages"][package_id] = checked["sha256"]
            receipt = load_json(fs.export("/" + manifest["build_receipt"]["path"]))
            require(receipt.get("status") == "private_candidate" and receipt.get("runtime_family") == "glibc"
                    and receipt["sdk_manifest_sha256"] == profile["sdk_binding"]["sdk_manifest_sha256"]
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
                linked, linked_digest = metadata_snapshot(local_receipt)
                require(linked["elf_sha256"] == digest and
                        linked["widgets_kit_manifest_sha256"] == bound["widgets_kit_manifest_sha256"],
                        "Installed product and local build receipt differ: " + path)
                binding = packaged_build_binding(linked, linked_digest)
                if "build_recipe_sha256" in binding:
                    require(receipt.get("revision") == manifest["revision"], "Installed product revision differs")
                for key, value in binding.items():
                    require(bound[key] == value, "Installed build recipe differs: " + path)
                if path == "/usr/bin/mobius-session.elf":
                    result["controller_pins"] = linked.get("session_image_sha256")
                kits.add(bound["widgets_kit_manifest_sha256"])
                result["elfs"][path] = digest
    require(isinstance(result["controller_pins"], dict), "Missing controller pins")
    for app, path in {"desktop": "/usr/bin/mobius.elf", "notes": "/usr/bin/notes.elf",
                      "demo": "/usr/bin/qt_demo.elf"}.items():
        require(result["controller_pins"].get(app) == result["elfs"][path], "Installed image differs from pin: " + app)
    require(len(kits) == 1, "Installed applications use different Widgets kits")
    result["widgets_kit_sha256"] = kits.pop()
    return result


def export_product_disk(destination, profile, packages, elfs, kit_sha256, *, source=None, action="install"):
    """Each xypm transaction is private. Publish only the verified final group."""
    require(action in ("install", "upgrade", "remove"), "Unknown product operation")
    require(source is not None or action == "install", "An existing disk is required")
    require(set(packages) == set(PRODUCTS), "Missing MU1 product XPK")
    require(not destination.exists() and not destination.is_symlink(), "Candidate already exists")
    original = sha_file(regular_image(source)[0]) if source is not None else None
    digests = {name: sha_file(path) for name, path in packages.items()}
    transactions = []
    with TemporaryDirectory(prefix="staging_", dir=destination.parent) as temp:
        temp = Path(temp)
        disk = source
        if disk is None:
            disk = temp / "blank.img"
            create_fat32(disk, 512)
        if action == "remove":
            previous = verify_product_disk(disk, profile, packages, elfs)
            require(previous["widgets_kit_sha256"] == kit_sha256, "Unexpected installed kit manifest")
        for package_id in PRODUCTS:
            candidate = temp / (package_id + ".img")
            args = ({"package_id": package_id} if action == "remove" else
                    {"package": packages[package_id], "expected_sha256": digests[package_id]})
            receipt = transact(disk, candidate, profile, action, require_initialized=action != "install", **args)
            require(receipt["id"] == package_id, "Wrong package for " + package_id)
            if disk == source:
                require(receipt["source_sha256"] == original, "Source disk changed before staging")
            else:
                disk.unlink()
            transactions.append({key: receipt[key] for key in ("id", "mutations", "verified_files")})
            disk = candidate
        if action == "remove":
            with Disk(disk, temp, True) as fs:
                require_recovered(fs)
                db = load_db(fs, profile, require_initialized=True)
                validate_dependencies(db)
                require(PRODUCTS.keys().isdisjoint(db["packages"]), "MU1 package remained installed")
                for name, package in packages.items():
                    manifest = verify_package(package, profile, digests[name])["manifest"]
                    require(all(fs.info("/" + item["path"]) is None for item in manifest["files"]),
                            "MU1 files remained after removal: " + name)
                report = {"removed_packages": digests, "inventory": {"files": verify_files(fs, db)}}
        else:
            report = verify_product_disk(disk, profile, packages, elfs)
            require(report["widgets_kit_sha256"] == kit_sha256, "Unexpected kit manifest")
            require(report["packages"] == digests, "Selected packages changed during staging")
        if source is not None:
            require(sha_file(source) == original, "Source disk changed during staging")
        report.update(action=action, transactions=transactions, source_disk_sha256=original,
                      disk_sha256=sha_file(disk), sdk_manifest_sha256=profile["sdk_binding"]["sdk_manifest_sha256"])
        os.link(disk, destination)
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("profile", "kit-manifest", "build", "mobius", "notes", "demo", "output"):
        p.add_argument("--" + name, required=True, type=Path)
    p.add_argument("--source-disk", type=Path, help="existing offline FAT32 image, preserved as supplied")
    p.add_argument("--action", choices=("install", "upgrade", "remove"), default="install",
                   help="for rollback use upgrade with the previous package set and matching receiver build")
    args = p.parse_args()
    profile, digest = metadata_snapshot(args.profile)
    packages = dict(zip(PRODUCTS, (args.mobius, args.notes, args.demo)))
    elfs = {"/" + name: args.build / filename for members in PRODUCTS.values()
            for name, filename in members.items()}
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    destination = output / ("removed.img" if args.action == "remove" else "installed.img")
    report = export_product_disk(destination, profile, packages, elfs, sha_file(args.kit_manifest),
                                 source=args.source_disk, action=args.action)
    report["profile_sha256"] = digest
    (output / "report.json").write_bytes(canonical(report))
    print("PASS MU1", args.action, "product disk:", report["disk_sha256"])


if __name__ == "__main__":
    main()
