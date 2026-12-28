#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Migrate a real profile with one desktop and open it with the rolled-back desktop."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from mobius_appearance_guest import guest_home, legacy, ocean, preferences, scheme_buttons, seed
from mobius_guest_frames import capture
from mobius_mu1_product_disk import PRODUCTS, export_product_disk, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, launched_apps, logout, pump, resources,
                                send_bytes, start_graphics, stop_graphics)
from mobius_mu1_xpk_lifecycle import inputs
from mobius_mu2_qt_guest import DEMO, NOTES, gesture, point
from xypm_format import load_json, require, sha_file
from xypm_image import Disk, query_image
from xypm_sdk_profile import metadata_snapshot

documents = {"跨版本笔记.txt": "升级前的中文笔记。\n保留正文。\n".encode(),
             "archive.txt": "Café λ\r\n第二行\r\n".encode("utf-8-sig")}


def seed_profile(disk, folder):
    seed(disk, folder, legacy)
    with Disk(disk, folder) as fs:
        for i, (name, data) in enumerate(documents.items()):
            path = str(guest_home / name)
            require(fs.info(path) is None, "existing document")
            source = folder / f"document_{i}"
            source.write_bytes(data)
            fs.command("import", path, source)
        fs.command("sync")


def check_profile(disk, folder, expected, report):
    with Disk(disk, folder, True) as fs:
        data = fs.export(preferences).read_bytes()
        if expected is None:
            settings = json.loads(data)
            for key, value in (json.loads(legacy) | {"version": 2, "scheme": "Daybreak"}).items():
                require(settings.get(key) == value, "missing migrated setting " + key)
            report["migrated"] = settings
        else:
            require(data == expected, "preferences changed")
        report["preferences_sha256"] = hashlib.sha256(data).hexdigest()
        report["preferences_bytes"] = len(data)
        report["documents"] = {}
        for name, content in documents.items():
            file = fs.export(str(guest_home / name))
            require(file.read_bytes() == content, "document changed: " + name)
            report["documents"][name] = {"bytes": len(content), "sha256": sha_file(file)}
    return data


def read_only_line(image):
    # In the packaged v1 shell the newer-format warning is the only line
    # between the Personalization heading and the first settings card.
    if image.size != (800, 600) or image.getpixel((550, 130)) != (222, 222, 222):
        return False
    pixels = image.load()
    ink = [x for y in range(120, 141) for x in range(255, 560) if max(pixels[x, y]) < 190]
    return len(ink) > 350 and min(ink) < 265 and 470 <= max(ink) <= 510 and not scheme_buttons(image)


def exercise(guest, output, report, upgrade, timeout):
    def frame(name, condition):
        pump(guest, 1)
        image = capture(guest.qmp, output, name, condition, timeout=60)
        report["frames"][name] = sha_file(output / (name + ".png"))
        print("PASS scanout", name, flush=True)
        return image

    guest.expect(b"xos64> ", timeout=90)
    send_bytes(guest, b"run\r")
    guest.expect_supervisor(trace=True, timeout=90)
    command(guest, "demo quiet", b"demo tasks")
    command(guest, "audio stop", b"xsh> ")
    report["baseline"] = resources(guest)
    services = start_graphics(guest)
    report["with_graphics"] = resources(guest)
    start = len(guest.output)
    send_bytes(guest, b"interactium-session /usr/bin/mobius-session.elf --mu1\r")
    dock = [point(guest, f"MU2_DOCK id={app} xy=", start, timeout) for app in (NOTES, DEMO)]
    spacing = dock[1][0] - dock[0][0]
    require(35 <= spacing <= 55, "unexpected Dock spacing")
    if upgrade:
        guest.expect(b"[mobius-settings] load scheme=Midnight legacy=1 readonly=0", start=start, timeout=60)
        guest.expect(b"[mobius-settings] publish scheme=0 initial=1 result=0", start=start, timeout=60)
    frame("desktop", lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220
          and (im.getpixel((12, 475)) == ocean) == upgrade)
    activated = len(guest.output)
    gesture(guest, (dock[0][0] - spacing, dock[0][1]))
    guest.expect(b"[mobius-setting] activated", start=activated, timeout=60)
    if upgrade:
        image = frame("legacy", lambda im: bool(scheme_buttons(im)))
        change = len(guest.output)
        gesture(guest, scheme_buttons(image)[1])
        guest.expect(b"[mobius-settings] saved scheme=Daybreak bytes=", start=change, timeout=60)
        guest.expect(b"[mobius-settings] publish scheme=1 initial=0 result=0", start=change, timeout=60)
        frame("daybreak", lambda im: bool(scheme_buttons(im)) and im.getpixel((12, 475)) != ocean)
    else:
        frame("read_only", read_only_line)
        require(b"[mobius-settings] publish" not in guest.output[start:], "unexpected v2 publisher")
    require(not launched_apps(guest.output[start:]), "unexpected application launch")
    gesture(guest, (12, 530))
    pump(guest, .8)
    logout(guest, len(guest.output), 0)
    report["after_logout"] = resources(guest)
    require(report["after_logout"] == report["with_graphics"], "session did not recover")
    counters = command(guest, "interactium-resources", b"[mobius-resources]")
    report["graphics"] = {}
    for name in ("grants", "attached", "sessions", "windows", "drawables", "pending_inputs"):
        require(re.search(rb"\b" + name.encode() + rb"=0/\d+", counters), "outstanding " + name)
        report["graphics"][name] = 0
    stop_graphics(guest, *services)
    command(guest, "sync", b"[files] sync=ok", timeout=60)
    report["after_services"] = resources(guest)
    require(report["after_services"] == report["baseline"], "service resources did not recover")


def run(args, image, profile, original, replacement, report, folder):
    def check(disk, selected):
        return verify_product_disk(disk, profile, selected["packages"], selected["elfs"])

    source = folder / "previous.img"
    shutil.copyfile(args.installed_disk, source)
    require(sha_file(source) == report["source_disk_sha256"], "changed source image")
    installed = report["installed"] = check(source, original)
    require(installed["widgets_kit_sha256"] == original["kit_sha256"], "unexpected original kit")
    seed_profile(source, folder)
    report["seed"] = {}
    saved = check_profile(source, folder, legacy, report["seed"])
    for phase, selected in (("upgrade", replacement), ("rollback", original)):
        record = report[phase] = {}
        disk = folder / (phase + ".img")
        product = record["product"] = export_product_disk(disk, profile, source=source, action="upgrade", **selected)
        if phase == "upgrade":
            require(all(product["packages"][key] != installed["packages"][key] for key in PRODUCTS),
                    "supply a replacement for every package")
        else:
            require(all(product[key] == value for key, value in installed.items()), "incomplete rollback")
        source.unlink()
        record["before"] = {}
        check_profile(disk, folder, saved, record["before"])
        print("PASS offline", phase, flush=True)
        out = args.output / phase
        out.mkdir()
        boot = record["boot"] = {"frames": {}}
        guest = Guest(image, phase, work_disk=disk, log_dir=out, cpus=1)
        try:
            boot["qemu"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
            exercise(guest, out, boot, phase == "upgrade", args.load_timeout)
        finally:
            guest.close()
            boot["serial_sha256"] = sha_file(out / (phase + "_serial.log"))
        record["after"] = {"disk_sha256": sha_file(disk)}
        saved = check_profile(disk, folder, None if phase == "upgrade" else saved, record["after"])
        require(all(product[key] == value for key, value in check(disk, selected).items()), "guest changed product")
        print("PASS guest", phase, flush=True)
        source = disk
    removed = folder / "removed.img"
    report["remove"] = export_product_disk(removed, profile, source=source, action="remove", **original)
    require(query_image(removed, profile)["packages"] == [], "installed packages after removal")
    report["remaining"] = {}
    check_profile(removed, folder, saved, report["remaining"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "profile", "installed-disk", "kit-manifest", "output",
                 "original-build", "original-packages", "replacement-build", "replacement-packages"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--load-timeout", type=int, default=900)
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)
    original = inputs(args.original_build, args.original_packages, args.kit_manifest)
    replacement = inputs(args.replacement_build, args.replacement_packages, args.kit_manifest)
    image = args.system / "xos-install.iso"
    manifest = args.system / "manifest.json"
    meta = load_json(manifest)
    profile, digest = metadata_snapshot(args.profile)
    drivers = [Path(__file__)] + [Path(sys.modules[name].__file__) for name in (
        "mobius_appearance_guest", "mobius_mu1_product_disk", "mobius_mu1_xpk_lifecycle",
        "mobius_mu1_qt_guest", "mobius_mu2_qt_guest", "mobius_guest_frames", "xypm_image",
        "xypm_format", "xypm_sdk_profile", "mobius_build_receipt", "boot_smoke")]
    frozen = {path: sha_file(path) for path in
              [*drivers, image, manifest, args.profile, args.kit_manifest, args.installed_disk]}
    require(frozen[image] == meta["artifacts"][image.name]["sha256"], "wrong XOS ISO")
    require(frozen[args.profile] == digest and frozen[args.kit_manifest] == original["kit_sha256"]
            == replacement["kit_sha256"], "profile or kit drift")
    report = {"status": "failed", "system_build_id": meta["build_id"], "iso_sha256": frozen[image],
              "manifest_sha256": frozen[manifest], "profile_sha256": digest,
              "drivers": {p.name: frozen[p] for p in drivers}, "source_disk_sha256": frozen[args.installed_disk],
              "receipts": {}}
    for label, selected in (("original", original), ("replacement", replacement)):
        receipts = report["receipts"][label] = {}
        for path in selected["packages"].values():
            frozen[path] = sha_file(path)
        for path in selected["elfs"].values():
            receipt = path.with_suffix(".receipt.json")
            frozen[path] = sha_file(path)
            receipts[receipt.name] = frozen[receipt] = sha_file(receipt)
    try:
        with TemporaryDirectory(dir=args.output) as temp:
            run(args, image, profile, original, replacement, report, Path(temp))
        require(all(sha_file(p) == sha for p, sha in frozen.items()), "test inputs changed")
        report["status"] = "passed"
        print("PASS upgrade, v1 migration, rollback, v2 read-only, remove, documents and resource recovery")
    finally:
        (args.output / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")


if __name__ == "__main__":
    main()
