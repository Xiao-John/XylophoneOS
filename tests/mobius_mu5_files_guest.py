#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Select, edit, save a copy and reopen a real Notes document from an installed Mobius desktop."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory

from mobius_guest_frames import capture
from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, launched_apps, logout, press, pump, resources,
                                send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import NOTES, geometry, gesture, point, title
from xypm_format import load_json, require, sha_file
from xypm_image import Disk

USERS = "/Users"
HOME = USERS + "/Developer"
FOLDER = HOME + "/00 Notes"
TEXT = "Café λ\r\nSecond line"
ORIGINAL = {"input.txt": TEXT.encode("utf-8-sig"), "invalid.txt": b"a\0b", "other.txt": b"untouched"}
EXPECTED = ORIGINAL | {"result.txt": ("xyz" + TEXT).encode("utf-8-sig")}


def seed(disk, folder):
    with Disk(disk, folder) as fs:
        for name in (USERS, HOME):
            if fs.info(name) is None:
                fs.command("mkdir", name)
            require(fs.info(name)["directory"], "missing folder " + name)
        require(fs.info(FOLDER) is None, "use an installation without the fixture directory")
        fs.command("mkdir", FOLDER)
        for name, data in ORIGINAL.items():
            local = Path(folder) / name
            local.write_bytes(data)
            fs.command("import", FOLDER + "/" + name, local)
        fs.command("sync")


def exercise(guest, output, report, timeout, reopen, picker_focus=False):
    def frame(label, condition):
        pump(guest, .7)
        image = capture(guest.qmp, output, label, condition, timeout=60)
        report["frames"][label] = sha_file(output / (label + ".png"))
        print("PASS scanout", label, flush=True)
        return image

    def click(xy, marker=None):
        start = len(guest.output)
        gesture(guest, xy)
        if marker:
            guest.expect(marker, start=start, timeout=60)
        return start

    def type_key(key, marker, modifier=None):
        start = len(guest.output)
        press(guest, key, modifier)
        guest.expect(marker, start=start, timeout=60)
        return start

    def picker(xy, save=False, count=None):
        begin = click(xy)
        mode = "save" if save else "open"
        prefix = f"EDITOR_PICKER_READY mode={mode} count=".encode()
        guest.expect(prefix, start=begin, timeout=60)
        guest.expect(b"\n", start=guest.output.index(prefix, begin), timeout=30)
        found = re.search(re.escape(prefix) + rb"(\d+) folder=(\d+)\r?\n", guest.output[begin:])
        require(found and int(found[2]) > 0 and (count is None or int(found[1]) == count),
                "wrong folder or partial listing")
        report["listings"].append({"mode": mode, "count": int(found[1]), "inode": int(found[2])})
        keys = ["accept", "up", "cancel"] + (["name"] if save else [])
        keys += ["row_" + str(i) for i in range(min(4, count or 1))]
        return {key: point(guest, f"EDITOR_POINT picker_{key}=", begin) for key in keys}

    guest.expect(b"xos64> ", timeout=90)
    send_bytes(guest, b"run\r")
    guest.expect_supervisor(trace=True, timeout=90)
    command(guest, "demo quiet", b"demo tasks")
    command(guest, "audio stop", b"xsh> ")
    report["baseline"] = resources(guest)
    services = start_graphics(guest)
    report["with_graphics"] = resources(guest)
    begin = len(guest.output)
    send_bytes(guest, b"interactium-session /usr/bin/mobius-session.elf --mu1\r")
    dock = point(guest, f"MU2_DOCK id={NOTES} xy=", begin, timeout)
    frame("desktop", lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220
          and im.getpixel((250, 170)) != im.getpixel((400, 350)))
    start = click(dock)
    editor = geometry(guest, NOTES, "editor", "ready", start, timeout)
    guest.expect(b"QT_EDITOR_READY", start=start, timeout=60)
    browse, save_as = (point(guest, "EDITOR_POINT " + name + "=", start) for name in ("browse", "save_as"))

    def primary(im, at):
        red, green, blue = im.getpixel((at[0] - 48, at[1]))
        return blue > 170 and blue > red + 60 and blue > green + 45

    def switch_away_and_back(label, accept):
        # Use the same window through both Dock operations. The next key must
        # reach the selected row or replace the selected text without a click.
        menu = len(guest.output)
        gesture(guest, dock, "right")
        minimize = point(guest, f"MU2_MENU id={NOTES} action=2 xy=", menu)
        guest.expect(b"active=1 popup=1", start=menu, timeout=60)
        pump(guest, .65)
        for action, button in ((2, minimize), (3, dock)):
            mark = click(button, f" action={action} result=".encode())
            start = guest.output.index(f" action={action} result=".encode(), mark)
            guest.expect(b"\n", start=start, timeout=15)
            match = re.search(rb"MU2_ACTION id=xos\.notes object=(\d+) action=" + str(action).encode()
                              + rb" result=0\r?\n", guest.output[mark:])
            require(match and int(match[1]) > 0, "failed picker window management")
            obj = int(match[1])
            require(report.setdefault("editor_object", obj) == obj, "picker window identity changed")
            report.setdefault("picker_actions", []).append(action)
            focus = f"[qpa-focus] object={obj} active="
            if action == 2:
                guest.expect((focus + "0 popup=0").encode(), start=menu, timeout=60)
                frame(label + "_minimized", lambda im: not title(im, editor))
            else:
                guest.expect((focus + "1 popup=0").encode(), start=mark, timeout=60)
                frame(label + "_restored", lambda im: title(im, editor) and primary(im, accept))

    home = picker(browse)
    frame("home", lambda im: title(im, editor) and primary(im, home["accept"]))
    click(home["row_0"])
    notes = picker(home["accept"], count=len(EXPECTED if reopen else ORIGINAL))
    if reopen:
        click(notes["row_3"])
        click(notes["accept"], f"EDITOR_OPEN_OK bytes={len(EXPECTED['result.txt'])}".encode())
        frame("reopened", lambda im: title(im, editor) and not primary(im, notes["accept"]))
    else:
        home = picker(notes["up"])
        click(home["cancel"], b"EDITOR_PICKER_CANCEL")
        home = picker(browse)
        click(home["row_0"])
        notes = picker(home["accept"], count=3)
        frame("notes", lambda im: title(im, editor) and primary(im, notes["accept"]))
        click(notes["row_1"])
        invalid = b"EDITOR_STATUS Open refused: requires valid UTF-8"
        if picker_focus:
            switch_away_and_back("row", notes["accept"])
            type_key("ret", invalid)
        else:
            click(notes["accept"], invalid)
        notes = picker(browse, count=3)
        click(notes["row_0"])
        click(notes["accept"], f"EDITOR_OPEN_OK bytes={len(ORIGINAL['input.txt'])}".encode())
        length = len(TEXT.replace("\r\n", "\n"))
        type_key("x", f"EDITOR_CHANGE characters={length+1}".encode())
        notes = picker(browse, count=3)
        click(notes["row_2"])
        guard = click(notes["accept"], b"EDITOR_UNSAVED_GUARD")
        cancel = point(guest, "EDITOR_POINT cancel=", guard)
        click(cancel, b"EDITOR_STATUS Modified")
        picker(save_as, save=True, count=3)
        type_key("esc", b"EDITOR_PICKER_CANCEL")
        save = picker(save_as, save=True, count=3)
        type_key("ret", b"EDITOR_PICKER_ERROR Name already in use")
        frame("conflict", lambda im: title(im, editor) and primary(im, save["accept"]))
        if picker_focus:
            switch_away_and_back("name", save["accept"])
        else:
            press(guest, "a", "ctrl")
        for key in ("r", "e", "s", "u", "l", "t", "dot", "t", "x", "t"):
            press(guest, key)
        click(save["accept"], f"EDITOR_SAVE_AS_OK bytes={len(ORIGINAL['input.txt'])+1}".encode())
        for delta, key in enumerate(("y", "z"), start=2):
            type_key(key, f"EDITOR_CHANGE characters={length+delta}".encode())
            mark = type_key("s", b"EDITOR_STATUS Saved, synced and byte-verified", "ctrl")
            require(f"EDITOR_SAVE_OK bytes={len(ORIGINAL['input.txt'])+delta}".encode() in guest.output[mark:],
                    "saved the wrong number of bytes")
        frame("saved", lambda im: title(im, editor) and not primary(im, save["accept"]))
    exited = click((editor["close_x"], editor["close_y"]), b"MU2_EXIT id=xos.notes outcome=1")
    guest.expect(b"outcome=1 code=0", start=exited, timeout=60)
    apps = launched_apps(guest.output[begin:])
    require([app["id"] for app in apps] == [NOTES] and guest.output[begin:].count(b"MU1_APP_ENDED") == 1,
            "unexpected session children")
    report["apps"] = apps
    require(b"XOS QPA: Interactium" not in guest.output[begin:], "failed display transport")
    gesture(guest, (36, 534))
    pump(guest, .7)
    logout(guest, len(guest.output), 0)
    report["after_logout"] = resources(guest)
    require(report["after_logout"] == report["with_graphics"], "session resource drift")
    counters = command(guest, "interactium-resources", b"[mobius-resources]")
    for name in ("grants", "attached", "sessions", "windows", "drawables", "pending_inputs"):
        require(re.search(rb"\b" + name.encode() + rb"=0/\d+", counters), "outstanding " + name)
    stop_graphics(guest, *services)
    command(guest, "sync", b"[files] sync=ok", timeout=45)
    report["after_services"] = resources(guest)
    require(report["after_services"] == report["baseline"], "graphics resource drift")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "build", "profile", "packages", "installed-disk", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--cpus", type=int, choices=(1, 4), default=1)
    parser.add_argument("--load-timeout", type=int, default=600)
    parser.add_argument("--picker-focus", action="store_true",
                        help="minimize and restore Notes while the file row or name is selected")
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = args.system / "xos-install.iso"
    manifest = args.system / "manifest.json"
    metadata = load_json(manifest)
    require(sha_file(image) == metadata["artifacts"][image.name]["sha256"], "wrong XOS ISO")
    packages = dict(zip(PRODUCTS, (args.packages / (name + ".xpk") for name in ("mobius", "notes", "qt_demo"))))
    elfs = {"/" + name: args.build / file for members in PRODUCTS.values() for name, file in members.items()}
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix(".receipt.json") for p in elfs.values()), Path(__file__)]
    frozen = {path: sha_file(path) for path in inputs}
    report = {"status": "failed", "system_build_id": metadata["build_id"], "iso_sha256": frozen[image],
              "manifest_sha256": frozen[manifest], "runner_sha256": frozen[Path(__file__)], "cpus": args.cpus,
              "profile_sha256": frozen[args.profile], "source_disk_sha256": frozen[args.installed_disk],
              "boots": {}}
    if args.picker_focus:
        report["picker_focus"] = True
    try:
        with TemporaryDirectory(dir=output) as tmp:
            disk = Path(tmp) / "work.img"
            shutil.copyfile(args.installed_disk, disk)
            profile = load_json(args.profile)
            report["installed"] = verify_product_disk(disk, profile, packages, elfs)
            seed(disk, tmp)
            for phase in ("edit", "reopen"):
                run = report["boots"][phase] = {"frames": {}, "listings": [], "files": {}}
                folder = output / phase
                folder.mkdir()
                guest = Guest(image, "mu5", work_disk=disk, log_dir=folder, cpus=args.cpus)
                try:
                    run["qemu"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
                    exercise(guest, folder, run, args.load_timeout, phase == "reopen", args.picker_focus)
                finally:
                    guest.close()
                    run["serial_sha256"] = sha_file(folder / "mu5_serial.log")
                with Disk(disk, tmp, True) as fs:
                    for name, content in EXPECTED.items():
                        saved = fs.export(FOLDER + "/" + name)
                        require(saved.read_bytes() == content, "changed disk bytes for " + name)
                        run["files"][name] = sha_file(saved)
                require(report["installed"] == verify_product_disk(disk, profile, packages, elfs), "product changed")
        require(all(sha_file(path) == digest for path, digest in frozen.items()), "qualification input changed")
        report["status"] = "passed"
        print("PASS installed Notes picker, unsaved guard, conflict, save as, Ctrl+S twice and cold reopen")
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
