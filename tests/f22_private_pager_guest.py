#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify native private writable Files-backed pager mappings and COW."""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import boot_smoke
from boot_smoke import Guest
from f22_file_pager_guest import (
    ADDRESS, PAGE, assert_reclaimed, compile_probe, create_gate, marker_rows, receipt_from, require, sample, spawn, wait_for,
)
from f22_shared_pager_guest import SOURCES as SHARED_SOURCES, fault, receipt_for
from make_work_disk import make_image
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from work_disk import transfer


DEFAULT = ("cold", "cold_copy", "split", "readonly", "copyout")
MODES = (*DEFAULT, "pressure")
CLIENT = "/bin/private_pager_client.elf"
PROVIDER = "/bin/private_pager_service.elf"
FIXTURES = ("tests/fixtures/vm2/private_pager_client.cpp", "tests/fixtures/vm2/private_pager_service.cpp")
SOURCES = (*FIXTURES, "tests/fixtures/vm2/private_pager_fixture.hpp", *SHARED_SOURCES,
           Path(__file__).resolve().relative_to(ROOT).as_posix())
PHASES = ("BASE", "BACKING", "WARM_A", "WARM_B", "WRITE_A", "OBSERVED_B", "RELEASED")
UNIQUE = {
    "cold": [0, 1, 2, 2, 2, 2, 2],
    "cold_copy": [0, 0, 1, 2, 2, 2, 2],
    "split": [0, 1, 1, 1, 2, 2, 2],
    "readonly": [0, 1, 1, 1, 1, 1, 1],
    "copyout": [0, 2, 2, 2, 4, 4, 4],
}
BYTES = 2 * PAGE + 37


def state(guest, before, *, endpoints, grants, frames, pins, tasks):
    pools, detail = before["ipc"].copy(), before["ipc_details"].copy()
    pools[0] += endpoints
    pools[6] += grants
    detail[2] += frames
    for _ in range(10):
        seen = sample(guest)
        if (seen["ipc"] == pools and seen["ipc_details"] == detail and
                seen["files"]["pinned"] == before["files"]["pinned"] + pins and
                seen["guest"][1] == before["guest"][1] + tasks):
            return seen
        pump(guest, 0.1)
    raise AssertionError(f"private pager resource state disagrees with the phase: {seen!r}")


def collect_unique(guest, start, provider, mode):
    counts = []
    for phase in PHASES:
        pid, count = receipt_from(guest, "F22_PRIVATE_UNIQUE_" + phase, start)
        require(pid == provider and count > 0, "private unique-page observation must come from the provider")
        counts.append(count)
    deltas = [count - counts[0] for count in counts]
    require(deltas == UNIQUE[mode], f"{mode}: expected {UNIQUE[mode]!r}, observed {deltas!r}")
    return [{"phase": phase.lower(), "unique_user_pages": count, "delta": delta}
            for phase, count, delta in zip(PHASES, counts, deltas, strict=True)]


def exited(guest, pid, outcome="exited"):
    return {"outcome": outcome, "code": wait_for(guest, pid, outcome)}


def run_case(guest, mode, source, prefix, diagnostic, record):
    initial = sample(guest)
    start = len(guest.output)
    profile = "probe" if diagnostic else "ordinary"
    record.update(mode=mode, status="failed", before=initial)
    provider = spawn(guest, PROVIDER, [mode, source, prefix, profile])
    consumers = []
    for side in ("A", "B"):
        owner, endpoint = receipt_from(guest, "F22_SHARED_READY_" + side, start)
        require(owner == provider and endpoint > 0, "pager endpoint ownership")
        client = spawn(guest, CLIENT, [mode, side.lower(), str(provider), str(endpoint), prefix, source, profile])
        receipt_for(guest, "F22_SHARED_MAPPED_" + side, start, (client, 0))
        consumers.append(client)
    first, second = consumers
    require(len({provider, first, second}) == 3, "independent provider and consumers required")
    record.update(provider_pid=provider, consumer_pids=consumers)
    record["cold"] = state(guest, initial, endpoints=2, grants=0, frames=0, pins=1, tasks=3)
    create_gate(guest, prefix + "g")
    pages = 2 if mode in ("copyout", "pressure") else 1
    receipt_for(guest, "F22_SHARED_WARM_A", start, (first, pages))
    receipt_for(guest, "F22_SHARED_WARM_B", start, (second, pages))
    receipt_for(guest, "F22_PRIVATE_MUTATION_A", start, (first, pages))
    receipt_for(guest, "F22_PRIVATE_MUTATION_B", start, (second, pages))
    if mode in ("cold", "cold_copy"):
        receipt_for(guest, "F22_PRIVATE_COLD_STORED", start, (first, 13))
    if mode == "split":
        receipt_for(guest, "F22_PRIVATE_FIRST_SPLIT", start, (first, 13))
    if mode in ("copyout", "pressure"):
        receipt_for(guest, "F22_PRIVATE_COLD_COPYOUT", start, (first, 1))
        receipt_for(guest, "F22_PRIVATE_COPYOUT_DONE", start, (first, 8))
    if mode == "pressure":
        receipt_for(guest, "F22_PRIVATE_COPYOUT_ROLLBACK", start, (1, 1))
        record["copyout_pressure_free_pages_before_and_after"] = [1, 1]

    grants = int(mode != "cold_copy")
    record["warm"] = state(guest, initial, endpoints=2, grants=grants, frames=grants * pages, pins=1, tasks=3)
    create_gate(guest, prefix + "r")
    receipt_for(guest, "F22_PRIVATE_GRANT_RELEASED", start, (provider, grants))
    record["released"] = state(guest, initial, endpoints=2, grants=0, frames=0, pins=1, tasks=3)
    if diagnostic:
        record["private_unique_user_pages"] = collect_unique(guest, start, provider, mode)
    elif b"F22_PRIVATE_UNIQUE_" in guest.output[start:]:
        raise AssertionError("ordinary guest emitted a private aggregate")

    exits = {}
    record["exits"] = exits
    if mode == "split":
        command(guest, f"kill {provider}", b"kill: accepted")
        exits["provider"] = exited(guest, provider, "killed")
        record["provider_reclaimed"] = state(guest, initial, endpoints=0, grants=0, frames=0, pins=0, tasks=2)
        create_gate(guest, prefix + "y")
        receipt_for(guest, "F22_PRIVATE_OFFLINE_WARM_WRITE", start, (second, 21))
        exits["second"] = fault(guest, second, ADDRESS + 16 * PAGE, start, False)

    create_gate(guest, prefix + "x")
    if mode == "readonly":
        receipt_for(guest, "F22_PRIVATE_READONLY_WRITE", start, (first, ADDRESS + 2 * PAGE))
        exits["first"] = fault(guest, first, ADDRESS + 2 * PAGE, start, False)
    else:
        receipt_for(guest, "F22_SHARED_UNMAPPED_A", start, (first, 0))
    if "second" not in exits:
        create_gate(guest, prefix + "y")
        receipt_for(guest, "F22_SHARED_UNMAPPED_B", start, (second, 0))

    if mode != "readonly":
        expected = [(second, BYTES), (first, BYTES)] if mode == "split" else [(first, BYTES)]
        require(marker_rows(bytes(guest.output[start:]), "F22_PRIVATE_FILE_UNCHANGED") == expected,
                "original Files bytes and length were not confirmed after private writes")
        record["immutable_file_bytes"] = BYTES
    create_gate(guest, prefix + "z")
    for owner, pid in (("first", first), ("second", second), ("provider", provider)):
        if owner not in exits:
            exits[owner] = exited(guest, pid)
    if mode != "split":
        receipt_for(guest, "F22_PRIVATE_PROVIDER_DONE", start, (provider, 0))
    require(b"F22_PAGER_FAIL" not in guest.output[start:], "native private pager fixture failed")
    record.update(after=assert_reclaimed(guest, initial), status="passed")


def run_guest(system, output, binaries, modes, diagnostic, pressure, report):
    with tempfile.TemporaryDirectory(prefix="xos_private_pager_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        for path, binary in zip((CLIENT, PROVIDER), binaries, strict=True):
            transfer(disk, "import", path, binary)
        source = folder / "source.bin"
        source.write_bytes(bytes((((index * 37) ^ (index // 31)) + 9) & 255 for index in range(BYTES)))
        inputs = report["inputs"]
        inputs["file_sha256"] = sha(source)
        for index in range(len(modes)):
            transfer(disk, "import", f"/private{index}.bin", source)
        inputs["initial_work_disk_sha256"] = sha(disk)
        original = boot_smoke.qemu_command

        def qemu_profile(*args, **kwargs):
            invocation = original(*args, **kwargs)
            require(invocation[invocation.index("-smp") + 1] == "1", "private pager fixture expects a single vCPU")
            if pressure:
                invocation[invocation.index("-m") + 1] = "64M"
            return invocation

        with patch.object(boot_smoke, "qemu_command", qemu_profile):
            guest = Guest(system / "xos-install.iso", "f22_private_pager", work_disk=disk, iso=True,
                          log_dir=output, qmp_enabled=False)
        try:
            qemu = guest.command[0]
            report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_sha256"] = sha(qemu)
            report["qemu_command"] = ["${QEMU}", *(arg.replace(str(system), "${SYSTEM}")
                .replace(str(folder), "${GUEST_SCRATCH}").replace(str(output), "${OUTPUT}")
                for arg in guest.command[1:])]
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            for index, mode in enumerate(modes):
                record = {}
                report["cases"].append(record)
                run_case(guest, mode, f"/private{index}.bin", f"/q{index}", diagnostic, record)
            require(sha(qemu) == report["qemu_sha256"] and sha(source) == inputs["file_sha256"], "guest input changed")
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=DEFAULT)
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--private-probe", action="store_true", help="sample a bound VM1/COW1 build")
    profile.add_argument("--pressure", action="store_true", help="run the two-page rollback in a 64 MiB ordinary guest")
    args = parser.parse_args()
    require(not args.pressure or not args.case, "pressure mode has its own exact case")
    modes = ("pressure",) if args.pressure else (args.case or DEFAULT)
    require(len(set(modes)) == len(modes), "each requested case must be unique")
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(output != system and not output.is_relative_to(system) and not system.is_relative_to(output),
            "report output overlaps the built system")
    output.mkdir(parents=True, exist_ok=False)
    profile = "ordinary"
    if args.private_probe:
        profile = "private_aggregate"
    elif args.pressure:
        profile = "pressure_64_mib"
    report = {"status": "failed", "entry": "native Xsh spawn-file", "cases": [], "profile": profile}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require(bool(manifest.get("vm1_probe")) == args.private_probe and
                bool(manifest.get("cow1_probe")) == args.private_probe, "selected kernel profile differs")
        sources = {name: sha(ROOT / name) for name in SOURCES}
        binaries = [compile_probe(system, output, ROOT / name) for name in FIXTURES]
        hashes = {binary.name: sha(binary) for binary in binaries}
        report["inputs"] = {"system_build_id": manifest["build_id"], "fixtures": sources, "binaries": hashes,
                            "system_manifest_sha256": sha(system / "manifest.json"),
                            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"),
                            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"]}
        run_guest(system, output, binaries, modes, args.private_probe, args.pressure, report)
        require(bind_system(system, args.system_source.resolve()) == manifest and
                all(sha(ROOT / name) == value for name, value in sources.items()) and
                all(sha(binary) == hashes[binary.name] for binary in binaries), "test or system inputs changed")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 private writable pager COW")


if __name__ == "__main__":
    main()
