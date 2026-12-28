#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install, interact with, upgrade and remove a standalone application on a resident desktop."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, launched_apps, logout, press, pump, resources,
                                 send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import DEMO, NOTES, geometry, gesture, point, title
from mobius_guest_frames import application_grid_ready, capture
from xypm_format import load_json, require, sha_file, verify_package
from xypm_image import Disk, query_image, transact

APP = "friends.palette"
COLORS = {1: ("#0f766e", "#1c6484"), 2: ("#4c43a3", "#813b82")}


def qualify(guest, folder, report, revision, fault, timeout):
    def frame(stage, condition):
        pump(guest, .5)
        image = capture(guest.qmp, folder, stage, condition, timeout=40)
        report["frames"][stage] = sha_file(folder / (stage + ".png"))
        print("PASS", folder.name, "scanout", stage, flush=True)
        return image

    def has_swatch(im, color):
        return im.getpixel((260, 211)) == tuple(bytes.fromhex(color[1:]))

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
    dock = {app: point(guest, f"MU2_DOCK id={app} xy=", start, timeout) for app in (NOTES, DEMO)}
    require(dock[NOTES] != dock[DEMO], "Overlapping resident applications")
    desktop = frame("desktop", lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220
                    and im.getpixel((250, 170)) != im.getpixel((400, 350)))
    begin = len(guest.output)
    gesture(guest, (296, 570))
    expected_count = int(bool(revision))
    marker = guest.expect_any((f"MU3_CATALOG count={expected_count}".encode(), b"MU3_CATALOG_ERROR",
                               f"MU3_CATALOG count={1 - expected_count}".encode()), start=begin, timeout=timeout)
    require(marker == f"MU3_CATALOG count={expected_count}".encode(),
            "Unexpected catalog " + repr(guest.output[begin:][-200:]))
    # The search field can appear before the compositor has finished the
    # lower rows. Wait for the blue Files icon in its final group as well.
    def catalog_ready(im):
        if not application_grid_ready(im):
            return False
        red, green, blue = im.getpixel((83, 560) if revision else (86, 452))
        return red < 35 and 105 < green < 185 and blue > 215

    catalog = frame("catalog", catalog_ready)
    report["items"] = re.findall(r"MU3_ITEM id=(\S+) status=(\d+) icon=(\d+)", guest.output[begin:].decode("utf-8", "replace"))
    if revision:
        status = "2" if fault == "descriptor" else "0"
        icon = "0" if fault in ("descriptor", "icon") else "1"
        require(report["items"] == [(APP, status, icon)], "Wrong installed metadata")
        color, changed = COLORS[revision]
        rgb = tuple(bytes.fromhex(color[1:]))
        if icon == "1":
            require(catalog.getpixel((87, 145)) == rgb, "Missing package RGBA icon")
        else:
            require(catalog.getpixel((87, 145)) != rgb, "Stale application icon")
        begin = len(guest.output)
        gesture(guest, (160, 159))
        if fault == "descriptor":
            pump(guest, 2)
            require(b"MU2_NOTICE Opening" not in guest.output[begin:], "Modified descriptor launched")
            press(guest, "esc")
        else:
            guest.expect(b"MU2_NOTICE Opening Palette", start=begin, timeout=60)
            guest.expect(f"MU3_APPROVED id={APP} revision={revision} argc=4".encode(), start=begin, timeout=timeout)
            if fault == "image":
                guest.expect(b"MU1_LAUNCH_FAILED id=friends.palette error=-1", start=begin, timeout=timeout)
                guest.expect(b"MU2_NOTICE Application permission denied", start=begin, timeout=60)
                frame("rejected", lambda im: im.getpixel((337, 572)) == desktop.getpixel((337, 572)))
            else:
                guest.expect(f"PALETTE_ARGV_OK revision={revision} argc=4".encode(), start=begin, timeout=timeout)
                guest.expect(f"PALETTE_COLOR revision={revision} value={color}".encode(), start=begin, timeout=60)
                window = geometry(guest, APP, "palette", "ready", begin)
                button = point(guest, "PALETTE_NEXT xy=", begin)
                report["geometry"] = window
                frame("opened", lambda im: title(im, window) and has_swatch(im, color))
                begin = len(guest.output)
                gesture(guest, button)
                guest.expect(f"PALETTE_COLOR revision={revision} value={changed}".encode(), start=begin, timeout=60)
                frame("changed", lambda im: title(im, window) and has_swatch(im, changed))
                report["colors"] = [color, changed]
                begin = len(guest.output)
                gesture(guest, (window["close_x"], window["close_y"]))
                guest.expect(b"MU2_EXIT id=friends.palette outcome=1", start=begin, timeout=90)
                guest.expect(b"outcome=1 code=0", start=begin, timeout=60)
    else:
        require(not report["items"] and all(catalog.getpixel((87, 145)) != tuple(bytes.fromhex(c[0][1:]))
                                            for c in COLORS.values()), "Removed package still visible")
        press(guest, "esc")
    report["launches"] = launched_apps(guest.output[start:])
    expected = [APP] if revision and fault not in ("descriptor", "image") else []
    require([item["id"] for item in report["launches"]] == expected, "Unexpected launches")
    frame("returned", lambda im: im.getpixel((337, 572)) == desktop.getpixel((337, 572)) and
          im.getpixel((260, 211)) == desktop.getpixel((260, 211)))
    gesture(guest, (36, 534))
    pump(guest, .7)
    logout(guest, len(guest.output), 0)
    report["after_logout"] = resources(guest)
    require(report["after_logout"] == report["with_graphics"], "Desktop resource drift")
    counts = command(guest, "interactium-resources", b"[mobius-resources]")
    for name in ("grants", "attached", "sessions", "windows", "drawables", "pending_inputs"):
        require(re.search(rb"\b" + name.encode() + rb"=0/\d+", counts), "Outstanding " + name)
    stop_graphics(guest, *services)
    report["after_services"] = resources(guest)
    require(report["after_services"] == report["baseline"], "Graphics resource drift")


def change_one_byte(disk, folder, fault):
    path = {"image": "/usr/bin/palette.elf", "descriptor": "/usr/share/friends.palette/mobius.json",
            "icon": "/usr/share/friends.palette/mobius.rgba"}[fault]
    with Disk(disk, folder, False) as fs:
        local = fs.export(path)
        before = sha_file(local)
        with local.open("r+b") as stream:
            stream.seek(-1, 2)
            replacement = stream.read(1)[0] ^ 1
            stream.seek(-1, 2)
            stream.write(bytes([replacement]))
        fs.command("remove", path)
        fs.command("import", path, local)
        fs.command("sync")
        after = sha_file(fs.export(path))
        require(after == sha_file(local) != before, "Fault material did not change")
        return {"path": path, "original": before, "modified": after}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "build", "profile", "packages", "external", "installed-disk", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--load-timeout", type=int, default=900)
    parser.add_argument("--fault", choices=("image", "icon", "descriptor"))
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    image = args.system / "xos-install.iso"
    manifest = args.system / "manifest.json"
    meta = load_json(manifest)
    packages = dict(zip(PRODUCTS, (args.packages / (name + ".xpk") for name in ("mobius", "notes", "qt_demo"))))
    elfs = {"/" + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    releases = [args.external / f"palette_{revision}.xpk" for revision in (1, 2)]
    profile = load_json(args.profile)
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix(".receipt.json") for p in elfs.values()), *releases, Path(__file__)]
    frozen = {p: sha_file(p) for p in inputs}
    require(meta["artifacts"][image.name]["sha256"] == frozen[image], "ISO differs")
    for binary in ("mobius", "mobius_session"):
        receipt = load_json(args.build / (binary + ".receipt.json"))
        require(receipt["catalog_packages"] == [frozen[p] for p in releases], "Unexpected catalogue selection")
    output = args.output.resolve()
    output.mkdir(parents=True)
    report = {"status": "failed", "system_build_id": meta["build_id"], "iso_sha256": frozen[image],
              "manifest_sha256": frozen[manifest], "runner_sha256": frozen[Path(__file__)],
              "profile_sha256": frozen[args.profile], "source_disk_sha256": frozen[args.installed_disk],
              "external_xpk_sha256": [frozen[p] for p in releases], "stages": {}}
    try:
        with TemporaryDirectory(dir=output) as temp:
            source = args.installed_disk
            for step, revision in (("install", 1), ("upgrade", 2), ("remove", 0)):
                folder = output / step
                folder.mkdir()
                disk = Path(temp) / (step + ".img")
                params = {"package_id": APP}
                if revision:
                    xpk = releases[revision - 1]
                    params = {"package": xpk, "expected_sha256": frozen[xpk]}
                transaction = transact(source, disk, profile, step, **params, require_initialized=True)
                del transaction["output"]
                stage = {"transaction": transaction, "revision": revision, "frames": {}}
                report["stages"][step] = stage
                stage["installed"] = verify_product_disk(disk, profile, packages, elfs)
                if revision:
                    record = query_image(disk, profile, "info", APP, require_initialized=True)
                    require(record["sha256"] == frozen[xpk] and record["manifest"] ==
                            verify_package(xpk, profile)["manifest"], "Installed release differs")
                else:
                    require(APP not in {p["id"] for p in query_image(disk, profile)["packages"]},
                            "Application still registered")
                if args.fault:
                    stage["fault"] = change_one_byte(disk, temp, args.fault)
                stage["boot_disk_sha256"] = sha_file(disk)
                guest = Guest(image, "mu3", work_disk=disk, log_dir=folder)
                try:
                    report["qemu"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
                    qualify(guest, folder, stage, revision, args.fault, args.load_timeout)
                finally:
                    guest.close()
                    stage["serial_sha256"] = sha_file(folder / "mu3_serial.log")
                stage["after_disk_sha256"] = sha_file(disk)
                if args.fault:
                    break
                require(stage["installed"] == verify_product_disk(disk, profile, packages, elfs),
                        "Managed products changed")
                if source != args.installed_disk:
                    source.unlink()
                source = disk
                print("PASS", step, "and recovery", flush=True)
        require(all(sha_file(p) == digest for p, digest in frozen.items()), "Qualification inputs changed")
        report["status"] = "passed"
        print("PASS MU3", args.fault or "install, launch, interact, upgrade and remove")
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
