#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Select a scheme on the real desktop while three independent Qt windows are running."""

import argparse
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory

from mobius_guest_frames import capture
from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, editor_key, launched_apps, logout, press,
                                 pump, resources, send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import DEMO, NOTES, geometry, gesture, point, title
from xypm_format import load_json, require, sha_file
from xypm_image import Disk

guest_home = PurePosixPath("/Users") / "Developer"
preferences = str(guest_home / ".config" / "Mobius" / "preferences.json")
legacy = b'{"version":1,"wallpaper":"Ocean","icons":"Large","seconds":true,"list":true}'
future = b'{"version":3,"scheme":"Daybreak","future":"retain"}'
ocean = (40, 104, 152)


def seed(disk, folder, data):
    with Disk(disk, folder) as fs:
        for directory in reversed(Path(preferences).parents[:-1]):
            if fs.info(str(directory)) is None:
                fs.command("mkdir", str(directory))
            require(fs.info(str(directory))["directory"], "missing preferences folder")
        require(fs.info(preferences) is None, "existing preferences on input disk")
        local = Path(folder) / "seed.json"
        local.write_bytes(data)
        fs.command("import", preferences, local)
        fs.command("sync")
        require(fs.export(preferences).read_bytes() == data, "bad seed")


def scheme_buttons(image):
    # Find the two solid button interiors. Their positions move with font
    # metrics, screen scale, and the warning banner on invalid settings.
    colors = ((23, 36, 59), (242, 247, 255))
    pixels = image.load()
    matches = []
    for y in range(110, 485, 2):
        row = [[], []]
        for x in range(215, 762, 3):
            rgb = pixels[x, y]
            if rgb == colors[0]:
                row[0].append(x)
            elif rgb == colors[1]:
                row[1].append(x)
        if min(map(len, row)) >= 30 and max(row[0]) < min(row[1]):
            matches.append((y, row))
    if len(matches) < 5:
        return None
    y, row = matches[len(matches) // 2]
    return [((items[0] + items[-1]) // 2, y) for items in row]


def bright_area(image, window, box):
    x, y = window["x"], window["y"]
    crop = image.crop((x+box[0], y+box[1], x+box[2], y+box[3]))
    pixels = crop.get_flattened_data() if hasattr(crop, "get_flattened_data") else crop.getdata()
    return sum(min(pixel) > 172 for pixel in pixels) * 100 // (crop.width * crop.height)


def exercise(guest, output, result, timeout, phase):
    def frame(name, condition):
        pump(guest, .8)
        image = capture(guest.qmp, output, name, condition, timeout=60)
        result["frames"][name] = sha_file(output / (name + ".png"))
        print("PASS scanout", phase, name, flush=True)
        return image

    def expect(marker, start, wait=70):
        guest.expect(marker.encode(), start=start, timeout=wait)

    def menu(app, action):
        start = len(guest.output)
        gesture(guest, dock[app], "right")
        location = point(guest, f"MU2_MENU id={app} action={action} xy=", start)
        expect("active=1 popup=1", start)
        pump(guest, .7)
        start = len(guest.output)
        gesture(guest, location)
        expect(f" action={action} result=0", start)
        action_line = re.search(rb"MU2_ACTION id=" + re.escape(app.encode()) +
                                rb" object=(\d+) action=" + str(action).encode() + rb" result=0", guest.output[start:])
        require(action_line, "managed wrong window")
        obj = int(action_line[1])
        result["management"].append([app, obj, action])
        pump(guest, .8)
        return obj

    def settings():
        start = len(guest.output)
        gesture(guest, gear)
        expect("[mobius-setting] activated", start)
        pump(guest, .9)
        return frame("appearance", lambda im: bool(scheme_buttons(im)))

    def switch(image, day):
        start = len(guest.output)
        gesture(guest, scheme_buttons(image)[int(day)])
        name = "Daybreak" if day else "Midnight"
        expect(f"[mobius-settings] saved scheme={name} bytes=", start)
        expect(f"[mobius-settings] publish scheme={int(day)} initial=0 result=0", start)
        expect(f"EDITOR_APPEARANCE scheme={int(day)} modified=1", start)
        expect(f"DEMO_APPEARANCE scheme={int(day)}", start)
        return frame(name.lower(), lambda im: bool(scheme_buttons(im)) and
                     (im.getpixel((12, 475)) != ocean) == day)

    def note(start, day):
        gesture(guest, dock[NOTES])
        window = geometry(guest, NOTES, "editor", "ready", start, timeout)
        expect("QT_EDITOR_READY", start)
        if day:
            expect("EDITOR_APPEARANCE scheme=1 modified=0", start)
        editor_key(guest)
        return window

    def note_visible(image, day):
        return title(image, editor) and ((bright_area(image, editor, (250, 184, 525, 300)) > 80) == day)

    def demo_visible(image, day):
        return (title(image, counter) and title(image, quick) and
                all((bright_area(image, window, (45, 45, 210, 139)) > 45) == day for window in (counter, quick)))

    guest.expect(b"xos64> ", timeout=90)
    send_bytes(guest, b"run\r")
    guest.expect_supervisor(trace=True, timeout=90)
    command(guest, "demo quiet", b"demo tasks")
    command(guest, "audio stop", b"xsh> ")
    result["baseline"] = resources(guest)
    services = start_graphics(guest)
    result["with_graphics"] = resources(guest)
    begin = len(guest.output)
    send_bytes(guest, b"interactium-session /usr/bin/mobius-session.elf --mu1\r")
    dock = {app: point(guest, f"MU2_DOCK id={app} xy=", begin, timeout) for app in (NOTES, DEMO)}
    spacing = dock[DEMO][0] - dock[NOTES][0]
    require(35 <= spacing <= 55, "unexpected Dock spacing")
    gear = dock[NOTES][0] - spacing, dock[NOTES][1]
    day = phase == "reopen"
    invalid = phase == "future"
    name = "Daybreak" if day else "Midnight"
    expect(f"[mobius-settings] load scheme={name} legacy={int(phase == 'switch')} readonly={int(invalid)}", begin)
    expect(f"[mobius-settings] publish scheme={int(day)} initial=1 result=0", begin)
    frame("desktop", lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220 and
          (invalid or ((im.getpixel((12,475)) != ocean) == day)))
    expected = []
    if invalid:
        image = settings()
        start = len(guest.output)
        gesture(guest, scheme_buttons(image)[1])
        pump(guest, 1.2)
        require(b"[mobius-settings] saved" not in guest.output[start:] and
                b"EDITOR_SAVE_STAGE" not in guest.output[start:] and
                b"initial=0" not in guest.output[start:], "read-only profile accepted a change")
        frame("read_only", lambda im: bool(scheme_buttons(im)))
    elif day:
        editor = note(len(guest.output), True)
        expected = [NOTES]
        frame("reopened_note", lambda im: note_visible(im, True))
        start = len(guest.output)
        gesture(guest, (editor["close_x"],editor["close_y"]))
        expect(f"MU2_EXIT id={NOTES} outcome=1", start)
        require(b"EDITOR_UNSAVED_GUARD" not in guest.output[start:], "scheme changed a clean document")
    else:
        expected = [NOTES, DEMO]
        editor = note(len(guest.output), False)
        start = len(guest.output)
        press(guest, "a")
        expect("EDITOR_CHANGE characters=1", start)
        frame("dark_note", lambda im: note_visible(im, False))
        notes_id = menu(NOTES, 2)
        start = len(guest.output)
        gesture(guest, dock[DEMO])
        counter = geometry(guest, DEMO, "counter", "ready", start, timeout)
        quick = geometry(guest, DEMO, "quick_note", "ready", start, timeout)
        frame("dark_demo", lambda im: demo_visible(im, False))
        demo_ids = {menu(DEMO, 2), menu(DEMO, 2)}
        require(len(demo_ids) == 2, "only one demo window minimized")
        image = settings()
        switched = switch(image, True)
        require(b"MU1_APP_ENDED" not in guest.output[begin:], "app closed during scheme change")
        require({menu(DEMO, 3), menu(DEMO, 3)} == demo_ids, "different Demo windows on restore")
        frame("light_demo", lambda im: demo_visible(im, True))
        require(menu(NOTES, 3) == notes_id, "different editor on restore")
        frame("light_note", lambda im: note_visible(im, True))
        start = len(guest.output)
        press(guest, "b")
        expect("EDITOR_CHANGE characters=2", start)
        gesture(guest, (editor["close_x"],editor["close_y"]))
        expect("EDITOR_UNSAVED_GUARD", start)
        discard = point(guest, "EDITOR_POINT discard=", start)
        frame("guard", lambda im: note_visible(im, True))
        gesture(guest, discard)
        expect(f"MU2_EXIT id={NOTES} outcome=1", start)
        for window in (counter, quick):
            started = len(guest.output)
            gesture(guest, (window["close_x"],window["close_y"]))
            if window is counter:
                geometry(guest, DEMO, "counter", "closed", started)
            else:
                expect(f"MU2_EXIT id={DEMO} outcome=1", started)
        require(switched.getpixel((12,475)) != ocean, "desktop tint did not change")
    result["launches"] = launched_apps(guest.output[begin:])
    require([item["id"] for item in result["launches"]] == expected and
            len({item["pid"] for item in result["launches"]}) == len(expected), "unexpected relaunch")
    gesture(guest, (12, 530))
    pump(guest, .8)
    logout(guest, len(guest.output), 0)
    result["after_logout"] = resources(guest)
    require(result["after_logout"] == result["with_graphics"], "session did not recover")
    counters = command(guest, "interactium-resources", b"[mobius-resources]")
    for name in ("grants", "attached", "sessions", "windows", "drawables", "pending_inputs"):
        require(re.search(rb"\b" + name.encode() + rb"=0/\d+", counters), "outstanding " + name)
    stop_graphics(guest, *services)
    command(guest, "sync", b"[files] sync=ok", timeout=60)
    result["after_services"] = resources(guest)
    require(result["baseline"] == result["after_services"], "service resources did not recover")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "build", "profile", "packages", "installed-disk", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--load-timeout", type=int, default=900)
    parser.add_argument("--future", action="store_true", help="try changing a profile from a newer desktop")
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = args.system / "xos-install.iso"
    manifest = args.system / "manifest.json"
    meta = load_json(manifest)
    require(sha_file(image) == meta["artifacts"][image.name]["sha256"], "wrong XOS ISO")
    packages = dict(zip(PRODUCTS, (args.packages / (name + ".xpk") for name in ("mobius", "notes", "qt_demo"))))
    elfs = {"/" + name: args.build / file for members in PRODUCTS.values() for name, file in members.items()}
    runners = [Path(__file__).with_name(name + ".py") for name in
               ("mobius_appearance_guest", "mobius_mu1_qt_guest", "mobius_mu2_qt_guest",
                "mobius_guest_frames", "mobius_mu1_product_disk")]
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix(".receipt.json") for p in elfs.values()), *runners]
    frozen = {p: sha_file(p) for p in inputs}
    report = {"status": "failed", "system_build_id": meta["build_id"], "iso_sha256": frozen[image],
              "manifest_sha256": frozen[manifest], "drivers": {p.name: frozen[p] for p in runners},
              "profile_sha256": frozen[args.profile], "source_disk_sha256": frozen[args.installed_disk],
              "boots": {}}
    try:
        with TemporaryDirectory(dir=output) as tmp:
            disk = Path(tmp) / "work.img"
            shutil.copyfile(args.installed_disk, disk)
            profile = load_json(args.profile)
            report["installed"] = verify_product_disk(disk, profile, packages, elfs)
            seed(disk, tmp, future if args.future else legacy)
            for phase in (("future",) if args.future else ("switch", "reopen")):
                run = report["boots"][phase] = {"frames": {}, "management": []}
                folder = output / phase
                folder.mkdir()
                guest = Guest(image, "appearance", work_disk=disk, log_dir=folder, cpus=1)
                try:
                    run["qemu"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
                    exercise(guest, folder, run, args.load_timeout, phase)
                finally:
                    guest.close()
                    run["serial_sha256"] = sha_file(folder / "appearance_serial.log")
                with Disk(disk, tmp, True) as fs:
                    saved = fs.export(preferences)
                    data = load_json(saved)
                    if args.future:
                        require(saved.read_bytes() == future, "future settings overwritten")
                    else:
                        for key, item in (json.loads(legacy) | {"version":2,"scheme":"Daybreak"}).items():
                            require(data[key] == item, "lost preference " + key)
                    require(report.setdefault("settings_sha256", sha_file(saved)) == sha_file(saved),
                            "startup rewrote settings")
                    report["settings"] = data
                require(report["installed"] == verify_product_disk(disk, profile, packages, elfs), "changed products")
        require(all(sha_file(p) == sha for p, sha in frozen.items()), "inputs changed during test")
        report["status"] = "passed"
        print("PASS", list(report["boots"]), "settings and resource recovery")
    finally:
        (output / "report.json").write_text(json.dumps(report,indent=2) + "\n")


if __name__ == "__main__":
    main()
