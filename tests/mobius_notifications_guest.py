#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check MU5 controller-sourced notifications on a packaged, resident Qt desktop."""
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
from mobius_mu1_qt_guest import (Guest, command, editor_key, launched_apps, logout, press, pump,
                                resources, send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import DEMO, NOTES, TEAL, geometry, gesture, point, title
from xypm_format import load_json, require, sha_file

ROOT = Path(__file__).resolve().parents[1]
CLOSED = (178, 197, 238)


def event(guest, start, prefix, pattern, timeout=60):
    guest.expect(prefix, start=start, timeout=timeout)
    offset = guest.output.index(prefix, start)
    guest.expect(b"\n", start=offset, timeout=15)
    line = guest.output[offset:guest.output.index(b"\n", offset)].rstrip(b"\r")
    match = re.fullmatch(re.escape(prefix) + pattern, line)
    require(match, "Unexpected notification event " + repr(line))
    return tuple(map(int, match.groups()))


def card(guest, start, app, phase, timeout):
    values = event(guest, start, f"MU5_CARD id={app} request=".encode(),
                   rb"(\d+) phase=(\d+) count=1 rect=(\d+),(\d+),(\d+),(\d+) "
                   rb"show=(-?\d+),(-?\d+) close=(\d+),(\d+) deadline_ns=(\d+)", timeout)
    request, state, x, y, width, height, sx, sy, cx, cy, deadline = values
    require(request > 1 and state == phase and deadline > 0, "Wrong launch record")
    require(width >= 200 and height >= 35 and x + width <= 800 and y + height <= 544,
            "Card covers the Dock or is outside the desktop")
    require(x <= cx < x + width and y <= cy < y + height, "Dismiss button clipped")
    if phase == 2:
        require(x <= sx < cx and y <= sy < y + height, "Show button clipped")
    else:
        require((sx, sy) == (-1, -1), "Show button on a closed application")
    return {"id": app, "request": request, "phase": phase, "deadline_ns": deadline,
            "rect": (x, y, width, height), "show": (sx, sy), "close": (cx, cy)}


def visible(image, entry):
    x, y, w, h = entry["rect"]
    if image.getpixel((x + 15, y + 20)) != (TEAL if entry["phase"] == 2 else CLOSED):
        return False
    # Wait for both rows and the lower part of the card. The first tile can
    # arrive before the rest of the controls in the real display service.
    if image.getpixel((x + w - 50, y + h - 3)) != (21, 34, 55):
        return False
    return all(sum(1 for i in range(x + 28, x + 175) for j in range(y + row, y + row + 14)
                   if min(image.getpixel((i, j))) > 125) >= 20 for row in (5, 21))


def exercise(guest, output, report, timeout):
    def frame(name, condition):
        image = capture(guest.qmp, output, name, condition, timeout=45)
        report["frames"][name] = sha_file(output / (name + ".png"))
        print("PASS scanout", name, flush=True)
        return image

    def enter():
        begin = len(guest.output)
        send_bytes(guest, b"interactium-session /usr/bin/mobius-session.elf --mu1\r")
        icons = {app: point(guest, f"MU2_DOCK id={app} xy=", begin, timeout) for app in (NOTES, DEMO)}
        require(icons[NOTES] != icons[DEMO], "Unexpected Dock geometry")
        return begin, icons

    def leave(expected_removed):
        gesture(guest, (36, 534))
        pump(guest, .5)
        start = len(guest.output)
        logout(guest, start, 0)
        guest.expect(f"MU5_CLEAR removed={expected_removed} count=0".encode(), start=start, timeout=30)
        recovered = resources(guest)
        require(recovered == report["with_graphics"], "Desktop resources drifted")
        counts = command(guest, "interactium-resources", b"[mobius-resources]")
        for name in ("grants", "attached", "sessions", "windows", "drawables", "pending_inputs"):
            require(re.search(rb"\b" + name.encode() + rb"=0/\d+", counts), "Outstanding " + name)
        report["after_logout"].append(recovered)

    guest.expect(b"xos64> ", timeout=90)
    send_bytes(guest, b"run\r")
    guest.expect_supervisor(trace=True, timeout=90)
    command(guest, "demo quiet", b"demo tasks")
    command(guest, "audio stop", b"xsh> ")
    report["baseline"] = resources(guest)
    services = start_graphics(guest)
    report["with_graphics"] = resources(guest)
    begin, icons = enter()

    def desktop_ready(image):
        return (image.size == (800, 600) and image.getpixel((337, 572))[2] > 220 and
                image.getpixel((250, 170)) != image.getpixel((400, 350)))

    background = frame("desktop", desktop_ready)
    start = len(guest.output)
    gesture(guest, icons[NOTES])
    opened = card(guest, start, NOTES, 2, timeout)
    report["notes_opened"] = opened
    editor = geometry(guest, NOTES, "editor", "ready", start, timeout)
    guest.expect(b"QT_EDITOR_READY", start=start, timeout=90)
    frame("notes_running", lambda image: title(image, editor) and visible(image, opened))
    editor_key(guest)
    x, y, _, h = opened["rect"]
    # Exclude the two buttons from comparisons so the real cursor can stay there.
    patch = (x + 4, y + 4, x + 175, y + h - 2)
    empty = background.crop(patch).tobytes()

    def gone(image):
        return image.crop(patch).tobytes() == empty

    start = len(guest.output)
    gesture(guest, opened["show"])
    app, = launched_apps(guest.output[begin:start])
    identity = f"id={NOTES} request={opened['request']}"
    expected = [f"MU5_QUERY {identity}",
                f"MU5_VERIFIED {identity} pid={app['pid']} generation={app['generation']}",
                "MU2_ACTION id=xos.notes object=", " action=1 result=0", f"MU5_DISMISS {identity} count=0"]
    offset = start
    for proof in expected:
        guest.expect(proof.encode(), start=offset, timeout=60)
        offset = guest.output.index(proof.encode(), offset) + len(proof)
    editor_key(guest)
    frame("notes_activated", lambda image: title(image, editor) and gone(image))
    start = len(guest.output)
    press(guest, "esc")
    closed = card(guest, start, NOTES, 3, 90)
    report["notes_closed"] = closed
    require(closed["request"] == opened["request"], "Wrong Notes instance closed")
    guest.expect(b"MU2_EXIT id=xos.notes outcome=1", start=start, timeout=60)
    frame("notes_closed", lambda image: visible(image, closed) and not title(image, editor))
    start = len(guest.output)
    gesture(guest, closed["close"])
    guest.expect(f"MU5_DISMISS {identity} count=0".encode(), start=start, timeout=60)
    require(b"MU5_QUERY" not in guest.output[start:], "Dismiss triggered an action")
    frame("dismissed", gone)

    start = len(guest.output)
    gesture(guest, icons[DEMO])
    running = card(guest, start, DEMO, 2, timeout)
    report["demo_opened"] = running
    counter = geometry(guest, DEMO, "counter", "ready", start, timeout)
    note = geometry(guest, DEMO, "quick_note", "ready", start, timeout)
    both = lambda image: title(image, counter) and title(image, note)
    frame("demo_running", lambda image: both(image) and visible(image, running))
    expired, = event(guest, start, b"MU5_EXPIRE removed=1 count=0 observed_ns=", rb"(\d+)", 120)
    require(expired >= running["deadline_ns"], "Notification expired early")
    report["expired_ns"] = expired
    frame("expired", lambda image: both(image) and gone(image))
    start = len(guest.output)
    gesture(guest, (counter["close_x"], counter["close_y"]))
    geometry(guest, DEMO, "counter", "closed", start)
    require(b"MU5_CARD" not in guest.output[start:], "One window was treated as a process exit")
    gesture(guest, (note["close_x"], note["close_y"]))
    final = card(guest, start, DEMO, 3, 90)
    report["demo_closed"] = final
    require(final["request"] == running["request"] != opened["request"], "Wrong Demo instance closed")
    guest.expect(b"MU2_EXIT id=friends.qt_demo outcome=1", start=start, timeout=60)
    frame("before_logout", lambda image: visible(image, final) and not title(image, note))
    report["launches"] = launched_apps(guest.output[begin:])
    require([item["id"] for item in report["launches"]] == [NOTES, DEMO], "Unexpected launch on Show")
    require(guest.output[begin:].count(b"MU5_QUERY ") == 1 and b"MU5_STALE" not in guest.output[begin:],
            "Unexpected controller query")
    leave(1)
    fresh, _ = enter()
    frame("next_session", lambda image: desktop_ready(image) and gone(image))
    require(b"MU5_CARD" not in guest.output[fresh:] and not launched_apps(guest.output[fresh:]),
            "Notification survived logout")
    leave(0)
    stop_graphics(guest, *services)
    report["after_services"] = resources(guest)
    require(report["after_services"] == report["baseline"], "Graphics resources drifted")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "build", "profile", "packages", "installed-disk", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--load-timeout", type=int, default=900)
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    image, manifest = args.system / "xos-install.iso", args.system / "manifest.json"
    meta = load_json(manifest)
    packages = dict(zip(PRODUCTS, (args.packages / (name + ".xpk") for name in ("mobius", "notes", "qt_demo"))))
    elfs = {"/" + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    profile = load_json(args.profile)
    files = [ROOT / "src/ports/qt6/aurora/shell" / name for name in ("resident_session.cpp", "session_notifications.h")]
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix(".receipt.json") for p in elfs.values()), *files, Path(__file__)]
    frozen = {p: sha_file(p) for p in inputs}
    require(meta["artifacts"][image.name]["sha256"] == frozen[image], "ISO differs")
    receipt = load_json(args.build / "mobius.receipt.json")
    for source in files:
        suffix = "/" + source.relative_to(ROOT).as_posix()
        require([digest for key, digest in receipt["inputs"].items() if key.endswith(suffix)] == [frozen[source]],
                "Notification source differs from the packaged desktop")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "system_build_id": meta["build_id"], "iso_sha256": frozen[image],
              "manifest_sha256": frozen[manifest], "runner_sha256": frozen[Path(__file__)],
              "profile_sha256": frozen[args.profile], "source_disk_sha256": frozen[args.installed_disk],
              "sources": {p.name: frozen[p] for p in files}, "frames": {}, "after_logout": []}
    try:
        with TemporaryDirectory(dir=output) as temp:
            disk = Path(temp) / "work.img"
            shutil.copyfile(args.installed_disk, disk)
            report["installed"] = verify_product_disk(disk, profile, packages, elfs)
            guest = Guest(image, "mu5_notifications", work_disk=disk, log_dir=output)
            try:
                report["qemu"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
                exercise(guest, output, report, args.load_timeout)
            finally:
                guest.close()
                report["serial_sha256"] = sha_file(output / "mu5_notifications_serial.log")
            require(report["installed"] == verify_product_disk(disk, profile, packages, elfs),
                    "Installed product changed")
        require(all(sha_file(p) == digest for p, digest in frozen.items()), "Qualification input changed")
        report["status"] = "passed"
        print("PASS authenticated notification action, dismissal, expiry and fresh desktop")
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
