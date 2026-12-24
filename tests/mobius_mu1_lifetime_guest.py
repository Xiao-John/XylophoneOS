#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Interrupt a live MU1 controller and compositor with their existing parent controls."""
import argparse
import json
import os
from pathlib import Path
import re
import tempfile

from mobius_session_guest import (FIXTURES, PORT, Guest, build, command, create_fat32, resources,
                                  restored, send_bytes, sha, transfer, tree_receipt)
from graphics_guest import start_graphics, stop_graphics

SESSION = "interactium-session /usr/bin/session.elf --mu1"


def recover(guest, graphics):
    run = command(guest, SESSION, b"kind=", timeout=90)
    assert b"MU1_FIXTURE_PASSED" in run and b"MU1_SESSION_REAPED children=2" in run
    assert b"kind=exited code=0" in run and restored(guest, graphics) == graphics


def interrupt_controller(guest, baseline):
    services = start_graphics(guest)
    graphics = resources(guest)
    mark = len(guest.output)
    send_bytes(guest, (SESSION + "\r").encode())
    guest.expect(b"MU1_FIXTURE_AT_CAPACITY", start=mark, timeout=90)
    send_bytes(guest, b"\x1b")
    guest.expect(b"kind=killed code=-27", start=mark, timeout=90)
    guest.expect_supervisor(start=mark)
    run = bytes(guest.output[mark:])
    pid = re.search(rb"\[loader\] started pid=(\d+) file=/usr/bin/session.elf", run)[1]
    assert b"cancelled_by_escape pid=" + pid in run and b"[wait] pid=" + pid + b" kind=killed" in run
    assert run.count(b"MU1_APP_STARTED id=") == 3 and b"MU1_APP_ENDED " not in run
    counters = command(guest, "interactium-resources", b"[mobius-resources]")
    assert re.search(rb"grants=0/\d+ attached=0/\d+ sessions=0/\d+ windows=0/\d+ drawables=0/\d+ pending_inputs=0/\d+", counters)
    after = restored(guest, graphics)
    assert after == graphics
    recover(guest, graphics)
    stop_graphics(guest, *services)
    assert restored(guest, baseline) == baseline
    return {"launcher_pid": int(pid), "outcome": "killed", "code": -27, "before": graphics, "after": after,
            "counters": next(line for line in counters.decode().splitlines() if line.startswith("[mobius-resources]")),
            "reopened": True}


def interrupt_compositor(guest, baseline):
    mark = len(guest.output)
    response = command(guest, "display-start", b"result=0")
    display = int(re.search(rb"\[display-start\] pid=(\d+)", response)[1])
    guest.expect(b"[display-service] ready", start=mark)
    before = resources(guest)
    run = command(guest, "/usr/bin/owner.elf", b"kind=", timeout=100)
    match = re.search(rb"MU1_OWNER_FOUR_LIVE compositor=(\d+) launcher=(\d+)", run)
    assert match and run.count(b"MU1_APP_STARTED id=") == 3
    assert b"MU1_OWNER_COMPOSITOR_KILLED" in run and b"MU1_SESSION_LOST" in run
    assert b"MU1_SESSION_REAPED children=4" in run and b"MU1_OWNER_LAUNCHER_EXIT code=2" in run
    assert b"kind=exited code=0" in run
    after = restored(guest, before)
    assert after == before
    mark = len(guest.output)
    response = command(guest, "interactium-start existing-display", b"[interactium-start] pid=")
    compositor = int(re.search(rb"\[interactium-start\] pid=(\d+)", response)[1])
    guest.expect(b"[interactium-service] ready", start=mark)
    recover(guest, resources(guest))
    stop_graphics(guest, display, compositor)
    assert restored(guest, baseline) == baseline
    return {"compositor_pid": int(match[1]), "compositor_outcome": "killed", "launcher_pid": int(match[2]),
            "launcher_outcome": "exited", "launcher_code": 2, "children_reaped": 4, "before": before,
            "after": after, "reopened_compositor_pid": compositor}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True, help="qualified guest ISO and system manifest")
    parser.add_argument("--fixture-system", type=Path, help="full system directory with the native SDK and compositor ELF")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    os.environ.setdefault("XOS_QMP_TRANSPORT", "pipe")
    system = args.system.resolve()
    fixture_system = (args.fixture_system or system).resolve()
    sdk = fixture_system / "sdk"
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed"}
    try:
        manifest = json.loads((system / "manifest.json").read_bytes())
        producer = json.loads((fixture_system / "manifest.json").read_bytes())
        image = system / "xos-install.iso"
        service = fixture_system / "user_interactiumd.image.elf"
        sdk_hash, files = tree_receipt(sdk)
        assert sha(image) == manifest["artifacts"][image.name]["sha256"]
        assert sha(service) == manifest["artifacts"][service.name]["sha256"] == producer["artifacts"][service.name]["sha256"]
        expected_sdk = {k[4:]: v["sha256"] for k, v in producer["artifacts"].items() if k.startswith("sdk/")}
        assert files == expected_sdk
        report.update(system_build_id=manifest["build_id"], fixture_system_build_id=producer["build_id"],
                      manifest_sha256=sha(system / "manifest.json"), native_sdk_sha256=sdk_hash,
                      iso_sha256=sha(image), compositor_sha256=sha(service), runner_sha256=sha(Path(__file__)),
                      sources={p.name: sha(p) for p in (*sorted(FIXTURES.glob("*")), PORT / "session.cpp") if p.is_file()})
        fixtures = output / "fixtures"
        fixtures.mkdir()
        payloads = build(sdk, fixtures, report, lifetime=True)
        with tempfile.TemporaryDirectory(prefix="mu1_lifetime_") as private:
            disk = Path(private) / "work.img"
            create_fat32(disk, 512)
            for folder in ("/usr", "/usr/bin", "/bin"):
                transfer(disk, "mkdir", folder)
            for path, src in {**payloads, "/usr/bin/owner.elf": fixtures / "owner.elf",
                              "/usr/bin/compositor.elf": service}.items():
                transfer(disk, "import", path, src)
            guest = Guest(image, "lifetime", iso=True, work_disk=disk, log_dir=output)
            try:
                guest.expect(b"xos64> ", timeout=90)
                send_bytes(guest, b"run\r")
                guest.expect_supervisor(trace=True, timeout=90)
                command(guest, "demo quiet", b"demo tasks")
                command(guest, "audio stop", b"xsh> ")
                baseline = report["baseline"] = resources(guest)
                report["controller_interrupted"] = interrupt_controller(guest, baseline)
                report["compositor_interrupted"] = interrupt_compositor(guest, baseline)
            finally:
                guest.close()
        report["status"] = "passed"
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
