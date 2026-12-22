#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Notes and the independent Aurora showcase in the same xsh MU1 session."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
from statistics import median
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from desktop_product_packages import press
from graphics_guest import start_graphics, stop_graphics
from make_work_disk import create_fat32
from mobius_glibc_guest import sha
from process_smoke import command, resources
from ssg_p3b_guest import click
from task_smoke import pump, send_bytes
from work_disk import transfer

APP_STARTED = rb"MU1_APP_STARTED id=([\w.]+) pid=(\d+) generation=(\d+)"
LOAD_TIMEOUT = 360


def desktop_button(guest, name, start, controls, label):
    prefix = b"DESKTOP_POINT name=" + name.encode() + b" xy="
    guest.expect(prefix, start=start, timeout=60)
    guest.expect(b"\n", start=guest.output.rfind(prefix) + len(prefix), timeout=60)
    point = re.findall(re.escape(prefix) + rb"(\d+),(\d+)\r?\n", guest.output[start:])[-1]
    controls[label] = list(map(int, point))
    click(guest, *controls[label])


def apps_page(guest, start):
    # An exit event can refresh the old page while the pointer crosses the dock.
    # Wait for the list requested by this selection before launching again.
    marker = b"DESKTOP_PAGE index=1"
    guest.expect(marker, start=start, timeout=60)
    return guest.output.index(marker, start)


def editor_ready(guest, start):
    ready = b"QT_EDITOR_READY"
    busy = b"DESKTOP_NOTICE Waiting for the previous launch request"
    result = guest.expect_any((ready, busy), start=start, timeout=LOAD_TIMEOUT)
    assert result == ready, result


def editor_key(guest):
    # The newly launched editor must own the first key without a pointer click.
    event = len(guest.output)
    press(guest, "right")
    guest.expect(b"EDITOR_KEY key=16777236 ", start=event, timeout=30)


def discard_edit(guest, start, stride):
    guest.expect(b"EDITOR_UNSAVED_GUARD", start=start, timeout=30)
    prefix = b"EDITOR_POINT discard="
    guest.expect(prefix, start=start, timeout=60)
    point = guest.output.index(prefix, start)
    guest.expect(b"\n", start=point, timeout=60)
    match = re.match(rb"EDITOR_POINT discard=(\d+),(\d+)\r?\n", guest.output[point:])
    assert match and b"MU1_APP_ENDED" not in guest.output[start:]
    guest.expect(f"stride={stride} ".encode(), start=point, timeout=30)
    discard = list(map(int, match.groups()))
    click(guest, *discard)
    return discard


def scanout(path):
    header, geometry, depth, pixels = path.read_bytes().split(b"\n", 3)
    assert (header, geometry, depth) == (b"P6", b"800 600", b"255") and len(pixels) == 800*600*3
    return pixels


def label_sha(pixels, rect):
    x, y, width, height = rect
    crop = b"".join(pixels[(row*800+x)*3:(row*800+x+width)*3] for row in range(y, y+height))
    return hashlib.sha256(crop).hexdigest()


def snapshot(guest, stage, folder, report, running_rect=None):
    # The producer logs frame commit before the display service presents its copy.
    path = folder / (stage + ".ppm")
    # Compare the page heading, clear of the toast, dock, cursor and running list.
    # Raising the desktop may expose the previous page before Qt repaints it.
    heading = slice(200 * 800 * 3, 265 * 800 * 3)
    reference = None
    if stage in ("home_with_demo", "survivor", "together"):
        home = scanout(folder / "ready.ppm")[heading]
        apps = scanout(folder / "apps_initial.ppm")[heading]
        assert home != apps, "Home and Apps must have distinct page headings"
        reference = home if stage == "home_with_demo" else apps
    stale_labels = set()
    if running_rect is not None:
        stale_labels.add(label_sha(scanout(folder / "apps_initial.ppm"), running_rect))
        if stage == "together":
            stale_labels.add(label_sha(scanout(folder / "survivor.ppm"), running_rect))
    until = time.monotonic() + 30
    while True:
        pump(guest, 0.5)
        guest.qmp("screendump", {"filename": str(path)})
        pixels = scanout(path)
        refreshed = running_rect is None or label_sha(pixels, running_rect) not in stale_labels
        if refreshed and (reference is None or pixels[heading] == reference):
            break
        assert time.monotonic() < until, "Stale desktop scanout at " + stage
    result = {"file": f"{folder.name}/{path.name}", "sha256": sha(path)}
    report["frames"][stage] = result
    return result


def notes_stride(guest, start):
    # Desktop is 800 pixels wide. The two showcase windows are 320 and 360.
    until = time.monotonic() + 90
    while time.monotonic() < until:
        for value in re.findall(rb"\[qpa-frame\] rects=\d+ stride=(\d+) ", guest.output[start:]):
            stride = int(value)
            if stride not in (3200, 1280, 1440):
                return stride
        pump(guest, 0.25)
    raise AssertionError("Missing frame from the windowed Notes application")


def running_frame(guest, stage, names, start, folder, report):
    text = "Running apps: " + ", ".join(names)
    prefix = f"DESKTOP_RUNNING count={len(names)} rect=".encode()
    pattern = re.escape(prefix) + rb"(\d+),(\d+),(\d+),(\d+) text=" + re.escape(text.encode()) + rb"\r?\n"
    guest.expect(b"text=" + text.encode(), start=start, timeout=60)
    guest.expect(b"\n", start=guest.output.rfind(b"text=" + text.encode()) + len(text) + 5, timeout=60)
    found = re.search(pattern, guest.output[start:])
    assert found is not None, guest.output[start:][-2000:]
    rect = list(map(int, found.groups()))
    x, y, width, height = rect
    assert width and height and x+width <= 800 and y+height <= 600
    # Re-selecting Apps can expose an already painted list. Verify its pixels
    # directly instead of expecting a new backing-store flush for the same text.
    if not stage:
        previous = report["frames"]["survivor"]["running_label"]
        assert rect == previous["rect"] and text == previous["text"]
        path = folder / f"survivor_{len(report['cycles'])+1:02d}.ppm"
        deadline = time.monotonic() + 30
        while True:
            pump(guest, 0.5)
            guest.qmp("screendump", {"filename": str(path)})
            if label_sha(scanout(path), rect) == previous["rgb_sha256"]:
                return
            assert time.monotonic() < deadline, "Stale running list after Notes exit"
    frame = snapshot(guest, stage, folder, report, running_rect=rect)
    pixels = scanout(folder / (stage + ".ppm"))
    frame["running_label"] = {"rect": rect, "text": text, "rgb_sha256": label_sha(pixels, rect)}


def enter_desktop(guest, start, began, folder, report, capture):
    guest.expect(b"[qpa-frame]", start=start, timeout=LOAD_TIMEOUT)
    report["first_frame_wall_s"] = round(time.monotonic()-began, 3)
    guest.expect(b"DESKTOP_READY", start=start, timeout=LOAD_TIMEOUT)
    report["desktop_ready_wall_s"] = round(time.monotonic()-began, 3)
    if capture:
        snapshot(guest, "ready", folder, report)
    apps = len(guest.output)
    press(guest, "l", "ctrl")
    apps = apps_page(guest, apps)
    report["first_action_wall_s"] = round(time.monotonic()-began, 3)
    guest.expect(b"text=Running apps: None", start=apps, timeout=60)
    empty = guest.output.index(b"text=Running apps: None", apps)
    guest.expect(b"stride=3200 ", start=empty, timeout=90)
    if capture:
        snapshot(guest, "apps_initial", folder, report)
    return apps


def logout(guest, start, expected):
    press(guest, "q", "ctrl")
    guest.expect(f"MU1_SESSION_REAPED children={expected}".encode(), start=start, timeout=60)
    guest.expect(b"kind=exited code=0", start=start, timeout=60)
    guest.expect_supervisor(start=start, timeout=60)


def launched_apps(data):
    return [{"id": app.decode(), "pid": int(pid), "generation": int(gen)}
            for app, pid, gen in re.findall(APP_STARTED, data)]


def exercise_desktop(guest, start, began, folder, report, app_cycles, hold_seconds, check_unsaved):
    controls = report["controls"] = {}
    report["frames"] = {}
    apps = enter_desktop(guest, start, began, folder, report, True)
    desktop_button(guest, "Qt Demo", apps, controls, "demo")
    guest.expect(b"MU1_APP_STARTED id=friends.qt_demo", start=apps, timeout=LOAD_TIMEOUT)
    for stride in (1280, 1440):
        guest.expect(f"stride={stride} ".encode(), start=apps, timeout=90)
    snapshot(guest, "showcase", folder, report)

    home = len(guest.output)
    desktop_button(guest, "Home", apps, controls, "home")
    guest.expect(b"DESKTOP_PAGE index=0", start=home, timeout=60)
    action = guest.output.index(b"DESKTOP_PAGE index=0", home)
    guest.expect(b"stride=3200 ", start=action, timeout=90)
    snapshot(guest, "home_with_demo", folder, report)
    demo, = launched_apps(guest.output[apps:home])
    assert demo["id"] == "friends.qt_demo"
    report["cycles"] = []
    page = home
    for index in range(app_cycles):
        selected = time.monotonic()
        before = len(guest.output)
        if index:
            desktop_button(guest, "Aurora Notes", page, controls, "reopen_notes")
        else:
            desktop_button(guest, "Notes", home, controls, "notes")
        editor_ready(guest, before)
        ready_elapsed = round(time.monotonic()-selected, 3)
        notes, = launched_apps(guest.output[before:])
        assert notes["id"] == "xos.notes" and demo["pid"] != notes["pid"]
        assert b"MU1_APP_ENDED " not in guest.output[before:]
        if not index:
            report["notes_stride"] = notes_stride(guest, before)
            snapshot(guest, "notes", folder, report)
        assert b"XOS QPA: Interactium focus failed" not in guest.output[before:]
        editor_key(guest)
        edited = check_unsaved and index == 0
        if edited:
            change = len(guest.output)
            press(guest, "a")
            guest.expect_any((b"EDITOR_CHANGE characters=1\n", b"EDITOR_CHANGE characters=1\r\n"), start=change, timeout=30)
        close = len(guest.output)
        close_began = time.monotonic()
        press(guest, "esc")
        if edited:
            report["unsaved_guard"] = {"discard": discard_edit(guest, close, report["notes_stride"])}
        guest.expect(b"DESKTOP_NOTICE Notes exited (code 0)", start=close, timeout=60)
        close_elapsed = round(time.monotonic()-close_began, 3)
        if not edited:
            assert b"EDITOR_UNSAVED_GUARD" not in guest.output[before:]
            assert b"EDITOR_CHANGE" not in guest.output[before:]
        assert f"MU1_APP_ENDED pid={notes['pid']} outcome=1 code=0".encode() in guest.output[close:]
        if index:
            # The Apps page also refreshes automatically on an exit notice.
            # Drain that reply before requesting a new snapshot from the dock.
            notice = guest.output.index(b"DESKTOP_NOTICE Notes exited (code 0)", close)
            guest.expect(b"text=Running apps: Qt Demo", start=notice, timeout=60)
        page = len(guest.output)
        desktop_button(guest, "Apps", home, controls, "apps")
        page = apps_page(guest, page)
        running_frame(guest, "survivor" if not index else None, ["Qt Demo"], page, folder, report)
        record = f"DESKTOP_RUNNING_APP index=0 id={demo['id']} pid={demo['pid']} generation={demo['generation']}"
        assert record.encode() in guest.output[page:]
        report["cycles"].append({"closed": notes, "survivor": demo, "selection_to_ready_wall_s": ready_elapsed,
                                 "escape_to_exit_notice_wall_s": close_elapsed})
        (folder / "cycles.json").write_text(json.dumps(report["cycles"], indent=2) + "\n")

    reopen = len(guest.output)
    desktop_button(guest, "Aurora Notes", page, controls, "reopen_notes")
    editor_ready(guest, reopen)
    guest.expect(f"stride={report['notes_stride']} ".encode(), start=reopen, timeout=90)
    snapshot(guest, "second_notes", folder, report)
    assert b"XOS QPA: Interactium focus failed" not in guest.output[start:]
    editor_key(guest)
    if hold_seconds:
        held = time.monotonic()
        samples = []
        while time.monotonic()-held < hold_seconds:
            editor_key(guest)
            samples.append(round(time.monotonic()-held, 3))
            (folder / "input_samples_s.json").write_text(json.dumps(samples) + "\n")
            pump(guest, min(30, max(0, hold_seconds - (time.monotonic()-held))))
        report["interactive_hold"] = {"wall_seconds": round(time.monotonic()-held, 3), "input_samples_s": samples}
    together = len(guest.output)
    click(guest, *controls["apps"])
    together = apps_page(guest, together)
    running_frame(guest, "together", ["Qt Demo", "Notes"], together, folder, report)
    assert report["frames"]["survivor"]["running_label"]["rgb_sha256"] != report["frames"]["together"]["running_label"]["rgb_sha256"]
    launched = launched_apps(guest.output[start:])
    assert [app["id"] for app in launched] == ["friends.qt_demo"] + ["xos.notes"] * (app_cycles+1)
    assert len({(app["pid"], app["generation"]) for app in launched}) == len(launched)
    for slot, app in enumerate([demo, launched[-1]]):
        record = f"DESKTOP_RUNNING_APP index={slot} id={app['id']} pid={app['pid']} generation={app['generation']}"
        assert record.encode() in guest.output[together:]
    report["launches"] = launched
    logout(guest, together, 2)
    assert guest.output[start:].count(b"DESKTOP_READY") == 1
    assert guest.output[start:].count(b"MU1_APP_ENDED ") == app_cycles
    # Selecting Home can restore the exact starting frame.
    distinct = ("showcase", "notes", "survivor", "together")
    assert len({report["frames"][stage]["sha256"] for stage in distinct}) == len(distinct)


def run_guest(image, disk, output, report, rounds, app_cycles, hold_seconds, *, baseline_only=False, check_unsaved=False):
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    guest = Guest(image, "mu1_qt", work_disk=disk, log_dir=output)
    try:
        report["qemu_version"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
        report["qemu_command"] = guest.command
        guest.expect(b"xos64> ", timeout=60)
        send_bytes(guest, b"run\r")
        guest.expect_supervisor(trace=True, timeout=60)
        command(guest, "demo quiet", b"demo tasks")
        command(guest, "audio stop", b"xsh> ")
        baseline = resources(guest)
        graphics = start_graphics(guest)
        with_graphics = resources(guest)
        report["baseline"], report["with_graphics"] = baseline, with_graphics
        report["rounds"] = []
        for index in range(rounds):
            folder = output / f"round_{index+1:02d}"
            folder.mkdir()
            result = {"status": "FAILED"}
            report["rounds"].append(result)
            start, began = len(guest.output), time.monotonic()
            send_bytes(guest, b"interactium-session /usr/bin/mobius-session.elf --mu1\r")
            if baseline_only:
                page = enter_desktop(guest, start, began, folder, result, False)
                logout(guest, page, 0)
                assert b"MU1_APP_STARTED" not in guest.output[start:]
            else:
                exercise_desktop(guest, start, began, folder, result, app_cycles,
                                 hold_seconds if index+1 == rounds else 0, check_unsaved)
            result["after_logout"] = resources(guest)
            assert result["after_logout"] == with_graphics
            counters = command(guest, "interactium-resources", b"[mobius-resources]")
            for label in ("grants", "attached", "sessions", "windows", "drawables", "pending_inputs"):
                assert re.search(rb"\b"+label.encode()+rb"=0/\d+", counters), counters
            result["status"] = "PASSED"
            if index == 0 and not baseline_only:
                checkpoint = {**report, "status": "FIRST_ROUND_PASSED"}
                (output / "first_round.json").write_text(json.dumps(checkpoint, indent=2) + "\n")
        stop_graphics(guest, *graphics)
        report["after_services"] = resources(guest)
        assert report["after_services"] == baseline
    finally:
        guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "session", "desktop", "notes", "showcase", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    for name in ("installed-disk", "profile", "package", "notes-package", "showcase-package"):
        parser.add_argument("--" + name, type=Path)
    parser.add_argument("--rounds", type=int, default=1, help="full resident sessions on one boot")
    parser.add_argument("--app-cycles", type=int, default=1, help="complete Notes launch/close cycles per session")
    parser.add_argument("--cold-samples", type=int, default=0,
                        help="measure only fresh-boot desktop first frame, ready and first action")
    parser.add_argument("--hold-seconds", type=int, default=0, help="interact with both apps present during the final round")
    parser.add_argument("--check-unsaved", action="store_true",
                        help="type one character in the first editor, verify the guard and discard the edit")
    args = parser.parse_args()
    inputs = [args.installed_disk, args.profile, args.package, args.notes_package, args.showcase_package]
    if any(inputs) and not all(inputs):
        parser.error("Supply the installed disk, SDK profile and all three packages together")
    if args.rounds <= 0 or args.hold_seconds < 0 or not 1 <= args.app_cycles <= 62 or args.cold_samples < 0:
        parser.error("Specify positive rounds, 1–62 Notes cycles and nonnegative hold and sample counts")
    if args.cold_samples and (args.rounds != 1 or args.app_cycles != 1 or args.hold_seconds or args.check_unsaved):
        parser.error("--cold-samples runs only the fresh-boot desktop measurement")
    image = args.system / "xos-install.iso"
    manifest_path = args.system / "manifest.json"
    manifest = json.loads(manifest_path.read_bytes())
    assert sha(image) == manifest["artifacts"][image.name]["sha256"]
    payloads = {"/usr/bin/mobius-session.elf": args.session, "/usr/bin/mobius.elf": args.desktop,
                "/usr/bin/notes.elf": args.notes, "/usr/bin/qt_demo.elf": args.showcase}
    output = args.output.resolve()
    output.mkdir(parents=True)
    report = {"status": "FAILED", "system_manifest_sha256": sha(manifest_path), "iso_sha256": sha(image),
              "system_build_id": manifest["build_id"], "elf_sha256": {k: sha(v) for k, v in payloads.items()}}
    try:
        with tempfile.TemporaryDirectory(prefix="xos_mu1_qt_") as temporary:
            disk = Path(temporary) / "work.img"
            if args.installed_disk:
                from mobius_mu1_product_disk import verify_product_disk
                packages = {"xos.mobius": args.package, "xos.notes": args.notes_package,
                            "friends.qt_demo": args.showcase_package}
                shutil.copyfile(args.installed_disk, disk)
                profile = json.loads(args.profile.read_bytes())
                report["profile_sha256"] = sha(args.profile)
                report["installed_packages"] = verify_product_disk(disk, profile, packages, payloads)
            else:
                create_fat32(disk, 512)
                for directory in ("/usr", "/usr/bin"):
                    transfer(disk, "mkdir", directory)
                for destination, source in payloads.items():
                    transfer(disk, "import", destination, source)
            report["work_disk_sha256"] = sha(disk)
            if args.cold_samples:
                report["cold_samples"] = []
                for index in range(args.cold_samples):
                    folder = output / f"cold_{index+1:02d}"
                    folder.mkdir()
                    sample_disk = Path(temporary) / "cold.img"
                    shutil.copyfile(disk, sample_disk)
                    sample = {}
                    report["cold_samples"].append(sample)
                    run_guest(image, sample_disk, folder, sample, 1, 1, 0, baseline_only=True)
                report["timing_wall_s"] = {}
                for key in ("first_frame_wall_s", "desktop_ready_wall_s", "first_action_wall_s"):
                    values = [r["rounds"][0][key] for r in report["cold_samples"]]
                    report["timing_wall_s"][key] = {"samples": values, "median": median(values), "max": max(values)}
            else:
                run_guest(image, disk, output, report, args.rounds, args.app_cycles, args.hold_seconds,
                          check_unsaved=args.check_unsaved)
            report["status"] = "PASSED"
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
