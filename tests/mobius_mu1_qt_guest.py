#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Launch the windowed Aurora showcase and Notes from one MU1 desktop."""

import argparse
import json
from pathlib import Path
import re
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
from process_smoke import resources
from ssg_p3b_guest import click
from task_smoke import pump, send_bytes
from work_disk import transfer


def desktop_button(guest, name, start):
    label = b"DESKTOP_POINT name=" + name.encode() + b" xy="
    guest.expect(label, start=start, timeout=30)
    guest.expect(b"\n", start=guest.output.rfind(label) + len(label))
    point = re.findall(re.escape(label) + rb"(\d+),(\d+)\r?\n", guest.output[start:])[-1]
    click(guest, *map(int, point))


def run_guest(image, disk, output, report):
    guest = Guest(image, "mu1_qt", work_disk=disk, log_dir=output)
    try:
        report["qemu_version"] = subprocess.check_output([guest.command[0], "--version"], text=True).splitlines()[0]
        guest.expect(b"xos64> ", timeout=60)
        send_bytes(guest, b"run\r")
        guest.expect_supervisor(trace=True, timeout=60)
        pump(guest, 1.5)
        baseline = resources(guest)
        graphics = start_graphics(guest)
        with_graphics = resources(guest)
        start = len(guest.output)
        before_launch = time.monotonic()
        send_bytes(guest, b"interactium-session /usr/bin/mobius-session.elf --mu1\r")
        guest.expect(b"DESKTOP_READY", start=start, timeout=360)
        report["desktop_ready_wall_s"] = round(time.monotonic() - before_launch, 3)
        guest.expect(b"[qpa-frame]", start=start, timeout=60)

        apps = len(guest.output)
        press(guest, "l", "ctrl")
        desktop_button(guest, "Qt Demo", apps)
        guest.expect(b"MU1_APP_STARTED id=friends.qt_demo", start=apps, timeout=360)
        # The showcase creates a 320x260 counter and a 360x320 notes window.
        for stride in (1280, 1440):
            guest.expect(f"stride={stride} ".encode(), start=apps, timeout=90)
        guest.qmp("screendump", {"filename": str(output / "showcase.ppm")})

        # Both showcase windows leave the desktop dock exposed.
        home = len(guest.output)
        desktop_button(guest, "Home", apps)
        guest.expect(b"DESKTOP_PAGE index=0", start=home)
        desktop_button(guest, "Notes", home)
        guest.expect(b"QT_EDITOR_READY", start=home, timeout=360)
        guest.qmp("screendump", {"filename": str(output / "notes.ppm")})
        launched = re.findall(rb"MU1_APP_STARTED id=([\w.]+) pid=(\d+) generation=(\d+)", guest.output[start:])
        assert [app for app, _, _ in launched] == [b"friends.qt_demo", b"xos.notes"]
        assert launched[0][1] != launched[1][1]
        assert b"MU1_APP_ENDED " not in guest.output[start:]
        report["applications"] = [
            {"id": app.decode(), "pid": int(pid), "generation": int(generation)} for app, pid, generation in launched
        ]

        close = len(guest.output)
        press(guest, "esc")
        guest.expect(b"DESKTOP_NOTICE Notes exited (code 0)", start=close, timeout=60)
        assert b"MU1_APP_ENDED pid=" + launched[1][1] + b" " in guest.output[close:]
        began_page = len(guest.output)
        desktop_button(guest, "Settings", home)
        guest.expect(b"DESKTOP_PAGE index=3", start=began_page)
        guest.qmp("screendump", {"filename": str(output / "desktop_after_notes.ppm")})
        press(guest, "q", "ctrl")
        guest.expect(b"MU1_SESSION_REAPED children=1", start=close, timeout=60)
        guest.expect(b"kind=exited code=0", start=began_page, timeout=60)
        guest.expect_supervisor(start=began_page)
        assert guest.output[start:].count(b"DESKTOP_READY") == 1
        assert b"MU1_APP_ENDED pid=" + launched[0][1] + b" " not in guest.output[start:]
        after_session = resources(guest)
        assert after_session == with_graphics
        stop_graphics(guest, *graphics)
        after_services = resources(guest)
        assert after_services == baseline
        report["resources"] = {"baseline": baseline, "with_graphics": with_graphics,
                               "after_session": after_session, "after_services": after_services}
        report["screenshots"] = {p.name: sha(p) for p in sorted(output.glob("*.ppm"))}
        assert len(set(report["screenshots"].values())) == 3
    finally:
        guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "session", "desktop", "notes", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--showcase", required=True, type=Path,
                        help="independent src/ports/qt6/aurora/interactium_showcase.cpp ELF pinned as --demo")
    args = parser.parse_args()
    image = args.system / "xos-install.iso"
    manifest_path = args.system / "manifest.json"
    manifest = json.loads(manifest_path.read_bytes())
    assert sha(image) == manifest["artifacts"][image.name]["sha256"]
    payloads = {"/usr/bin/mobius-session.elf": args.session, "/usr/bin/mobius.elf": args.desktop,
                "/bin/notes.elf": args.notes, "/usr/bin/qt_demo.elf": args.showcase}
    output = args.output.resolve()
    output.mkdir(parents=True)
    report = {"status": "FAILED", "system_manifest_sha256": sha(manifest_path), "iso_sha256": sha(image),
              "system_build_id": manifest["build_id"], "elf_sha256": {k: sha(v) for k, v in payloads.items()}}
    try:
        with tempfile.TemporaryDirectory(prefix="xos_mu1_qt_") as temporary:
            disk = Path(temporary) / "work.img"
            create_fat32(disk, 512)
            for directory in ("/bin", "/usr", "/usr/bin"):
                transfer(disk, "mkdir", directory)
            for destination, source in payloads.items():
                transfer(disk, "import", destination, source)
            report["work_disk_sha256"] = sha(disk)
            run_guest(image, disk, output, report)
            report["status"] = "PASSED"
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
