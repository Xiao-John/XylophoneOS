#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the installed MU1 XPKs through the authenticated Pumpkin desktop."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from threading import Event
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import pumpkin_user_login as operator
from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from pumpkin_generation_authority import generation_authority
from pumpkin_mobius_guest import monitor

WIDTH, HEIGHT = 800, 600
PUBLIC_BYTES = 512 * 1024**2


def install_public_volume(state, public, expected):
    """Keep the fresh, private Pumpkin tail outside the package image."""
    operator.prepare(state)
    assert public.stat().st_size == PUBLIC_BYTES
    with public.open("rb") as source, (state / "work.img").open("r+b") as target:
        for sector in (0, 6):
            source.seek(sector * 512 + 32)
            assert struct.unpack("<I", source.read(4)) == (PUBLIC_BYTES // 512,)
        source.seek(0)
        shutil.copyfileobj(source, target, 1 << 20)
        assert target.tell() == PUBLIC_BYTES
        target.flush()
        os.fsync(target.fileno())
        target.seek(0)
        readback = hashlib.sha256()
        for _ in range(PUBLIC_BYTES >> 20):
            readback.update(target.read(1 << 20))
        assert readback.hexdigest() == expected
        assert target.read(8) == b"XOSPRIV1"


def pixels(path, *, allow_boot_mode=False):
    magic, size, depth, data = path.read_bytes().split(b"\n", 3)
    if allow_boot_mode and size != b"800 600":
        return None
    assert (magic, size, depth) == (b"P6", b"800 600", b"255") and len(data) == WIDTH * HEIGHT * 3
    return data


def crop(data, rect):
    x, y, w, h = rect
    assert min(x, y) >= 0 and w > 0 and h > 0 and x + w <= WIDTH and y + h <= HEIGHT
    return b"".join(data[3 * (row * WIDTH + x):3 * (row * WIDTH + x + w)] for row in range(y, y + h))


def near(a, b):
    return max(abs(x - y) for x, y in zip(a, b)) <= 12


def compare_frame(data, expected, previous, label):
    if label:
        rect = label["rect"]
        assert crop(expected, rect) != crop(previous, rect), "Reference label must distinguish live states"
        return crop(data, rect) == crop(expected, rect)
    # Sample across the display. For transitions use the points that changed
    # from the previous reference, so matching the desktop wallpaper is insufficient.
    points = range(0, len(expected), 3 * 37)
    if previous:
        points = [i for i in points if not near(expected[i:i+3], previous[i:i+3])]
        assert len(points) >= 96, "Reference screens have too little distinguishing content"
    total = len(points)
    matched = sum(near(data[i:i+3], expected[i:i+3]) for i in points)
    return matched >= total * 0.92


def wait_frame(screen, future, name, reference, previous, output, result):
    reference_pixels, label = reference
    end = time.monotonic() + 360
    path = output / (name + ".ppm")
    while time.monotonic() < end:
        if future.done():
            raise RuntimeError(f"Pumpkin session ended before {name}: {future.result()}")
        screen.qmp("screendump", {"filename": str(path)})
        data = pixels(path, allow_boot_mode=name == "ready")
        if data is not None and compare_frame(data, reference_pixels, previous, label):
            result[name] = {"sha256": operator.digest(path), "file": path.name}
            if label:
                result[name]["running_label"] = label
            return
        time.sleep(.2)
    raise AssertionError("Pumpkin scanout did not reach " + name)


def click(screen, xy):
    x, y = xy
    assert 0 <= x < WIDTH and 0 <= y < HEIGHT
    def move(dx, dy):
        screen.qmp("input-send-event", {"events": [
            {"type": "rel", "data": {"axis": "x", "value": dx}},
            {"type": "rel", "data": {"axis": "y", "value": dy}}]})
        time.sleep(.025)
    for _ in range(10):
        move(-100, -100)
    for offset in range(0, max(x, y), 80):
        move(min(80, max(0, x-offset)), min(80, max(0, y-offset)))
    for down in (True, False):
        screen.qmp("input-send-event", {"events": [{"type": "btn", "data": {"button": "left", "down": down}}]})
        time.sleep(.1)


def exercise(system, state, wallet, controls, refs, output, report, *, revoke=False):
    revoke_requested = Event()
    addresses, machines = [], []
    make_command, start = operator.qemu_command, operator.private_vm

    def command(*args, **kwargs):
        addresses.append(kwargs["qmp"])
        return make_command(*args, **kwargs)

    def start_guest(*args, **kwargs):
        machine = start(*args, **kwargs)
        machines.append(machine.process)
        return machine

    end = time.monotonic() + 30
    with ExitStack() as stack:
        stack.enter_context(patch.object(operator, "qemu_command", command))
        stack.enter_context(patch.object(operator, "private_vm", start_guest))
        pool = stack.enter_context(ThreadPoolExecutor(max_workers=1))
        mode = "desktop-admin" if revoke else "desktop"
        result = pool.submit(operator.operate, system, state, mode, wallet,
                             revoke_requested=revoke_requested.is_set if revoke else None)
        try:
            while not addresses or not addresses[0].exists():
                if result.done():
                    raise RuntimeError(f"Pumpkin ended before opening graphics: {result.result()}")
                assert time.monotonic() < end, "Pumpkin QMP did not start"
                time.sleep(.05)
            screen = monitor(addresses[0])
            stack.callback(screen.close)

            def observe(name, previous=None):
                wait_frame(screen, result, name, refs[name], refs[previous][0] if previous else None,
                           output, report["frames"])

            def press(key):
                for down in (True, False):
                    screen.qmp("input-send-event", {"events": [
                        {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": key}}}]})
                time.sleep(.1)

            observe("ready")
            screen.press_ctrl("l")
            observe("apps_initial", "ready")
            click(screen, controls["demo"])
            observe("showcase", "apps_initial")
            click(screen, controls["home"])
            observe("home_with_demo", "showcase")
            click(screen, controls["notes"])
            observe("notes", "home_with_demo")
            # Match xsh without a click that would mask missing launch focus.
            press("right")
            if not revoke:
                press("esc")
                time.sleep(.5)
                click(screen, controls["apps"])
                observe("survivor", "together")
                click(screen, controls["reopen_notes"])
                observe("second_notes", "survivor")
                press("right")
            click(screen, controls["apps"])
            observe("together", "survivor")
            if revoke:
                screen.close()
                revoke_requested.set()
                assert result.result(timeout=375) == operator.desktop_revoked
            else:
                screen.press_ctrl("q")
                screen.close()
                assert result.result(timeout=120) == 1, "Pumpkin did not confirm logout and resource recovery"
        finally:
            if not result.done() and machines:
                machines[0].terminate()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("system", "disk", "profile", "build", "mobius", "notes", "demo", "xsh-report", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    system = args.system.resolve()
    binding = operator.bind_system(system)
    manifest = json.loads((system / "manifest.json").read_bytes())
    profile = json.loads(args.profile.read_bytes())
    packages = dict(zip(PRODUCTS, (args.mobius, args.notes, args.demo)))
    elfs = {"/" + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    installation = verify_product_disk(args.disk, profile, packages, elfs)
    controller = elfs["/usr/bin/mobius-session.elf"]
    assert manifest["pumpkin_mu1_controller"] == {"sha256": operator.digest(controller), "bytes": controller.stat().st_size}
    disk_digest = operator.digest(args.disk)
    reference = json.loads(args.xsh_report.read_bytes())
    assert reference["work_disk_sha256"] == disk_digest
    assert reference["elf_sha256"] == installation["elfs"] and reference["installed_packages"] == installation
    assert reference["status"] in ("FIRST_ROUND_PASSED", "PASSED")
    first = reference["rounds"][0]
    assert first["status"] == "PASSED"
    frames = {}
    for name in ("ready", "apps_initial", "showcase", "home_with_demo", "notes", "survivor", "second_notes", "together"):
        item = first["frames"][name]
        path = args.xsh_report.parent / item["file"]
        assert operator.digest(path) == item["sha256"]
        frames[name] = pixels(path), item.get("running_label")
    for name, expected in (("survivor", "Running apps: Qt Demo"), ("together", "Running apps: Qt Demo, Notes")):
        rgb, label = frames[name]
        assert label["text"] == expected
        assert hashlib.sha256(crop(rgb, label["rect"])).hexdigest() == label["rgb_sha256"]
    assert frames["survivor"][1]["rect"] == frames["together"][1]["rect"]
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "system_build_id": binding[0], "system_manifest_sha256": binding[1],
              "artifacts": binding[2], "installed_packages": installation, "work_disk_sha256": disk_digest,
              "xsh_report_sha256": operator.digest(args.xsh_report), "frames": {}, "checks": [],
              "runner_sha256": operator.digest(Path(__file__)), "operator_sha256": operator.digest(Path(operator.__file__))}
    qemu = operator.qemu_command(system / "xos-install.iso", iso=True)[0]
    report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True).splitlines()[0]
    try:
        with tempfile.TemporaryDirectory(prefix="mu1_login_") as private:
            state, wallet = Path(private) / "installation", Path(private) / "wallet"
            install_public_volume(state, args.disk, disk_digest)
            assert operator.operate(system, state, "enroll", wallet) == 1
            authority = generation_authority(state / "authority", operator.realm)
            mark = authority.read()
            assert mark.revision == 2
            exercise(system, state, wallet, first["controls"], frames, output, report)
            report["checks"].append("authenticated resident controller and two independent Qt apps")
            assert authority.read() == mark and operator.operate(system, state, "login", wallet) == 1
            report["checks"].append("confirmed logout, resource baseline and re-login with original account")
            revocation = output / "revocation"
            revocation.mkdir()
            report["revocation"] = {"frames": {}}
            exercise(system, state, wallet, first["controls"], frames, revocation, report["revocation"], revoke=True)
            assert authority.read().revision == mark.revision + 1
            assert operator.operate(system, state, "login", wallet) == 2
            report["checks"].append("visible two-app session revoked, resources recovered, later login denied")
        assert operator.bind_system(system) == binding
        assert operator.digest(args.disk) == disk_digest
        report["status"] = "passed"
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
