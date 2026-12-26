#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise two adjacent read-only file mappings from independent user pagers."""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f22_file_pager_guest import (
    ADDRESS, PAGE, assert_reclaimed, compile_probe, create_gate, marker_rows,
    receipt_from, require, sample, spawn, wait_for,
)
from make_work_disk import make_image
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from work_disk import transfer


MODES = ("exact", "warm_loss", "cold_loss")
FIXTURES = ROOT / "tests/fixtures/vm2"
CLIENT = "/bin/multi_pager_client.elf"
SERVICE = "/bin/multi_pager_service.elf"
SOURCES = (FIXTURES / "multi_file_pager_client.cpp", FIXTURES / "multi_file_pager_service.cpp",
           FIXTURES / "multi_file_pager_fixture.hpp", FIXTURES / "file_pager_fixture.hpp",
           ROOT / "tests/f22_file_pager_guest.py", Path(__file__).resolve())


def start_provider(guest, side, path):
    start = len(guest.output)
    pid = spawn(guest, SERVICE, [side, path])
    reported, endpoint = receipt_from(guest, "F22_MULTI_PROVIDER_READY", start)
    require(pid == reported and endpoint, f"{side} pager did not report its endpoint")
    return pid, str(endpoint)


def only_right_remains(guest, before):
    expected_ipc = before["ipc"].copy()
    expected_ipc[0] += 1
    for _ in range(10):
        observed = sample(guest)
        if (observed["ipc"] == expected_ipc and observed["ipc_details"] == before["ipc_details"] and
                observed["files"]["pinned"] == before["files"]["pinned"] + 1 and
                observed["guest"][1] == before["guest"][1] + 2):
            return observed
        pump(guest, 0.1)
    raise AssertionError(f"left provider resources do not disappear independently: {observed!r}")


def run_case(guest, mode, paths, record):
    left_path, right_path, go, resume = paths
    before = sample(guest)
    start = len(guest.output)
    record.update(mode=mode, status="failed", before=before)
    left, left_handle = start_provider(guest, "left", left_path)
    right, right_handle = start_provider(guest, "right", right_path)
    client = spawn(guest, CLIENT, [mode, str(left), left_handle, str(right), right_handle, go, resume])
    record.update(client_pid=client, left_pid=left, right_pid=right)

    if mode == "old":
        require(receipt_from(guest, "F22_MULTI_OLD_REJECT", start) == (client, 1),
                "old kernel did not reject the second map with its first map unchanged")
        wait_for(guest, client, "exited")
        wait_for(guest, left, "exited")
        command(guest, f"kill {right}", b"kill: accepted")
        wait_for(guest, right, "killed")
    else:
        require(receipt_from(guest, "F22_MULTI_MAPPED", start) == (client, 2),
                "failed to establish both zero-resident mappings")
        live = sample(guest)
        expected_ipc = before["ipc"].copy()
        expected_ipc[0] += 2
        require(live["ipc"] == expected_ipc and live["ipc_details"] == before["ipc_details"] and
                live["files"]["pinned"] == before["files"]["pinned"] + 2,
                "both mappings must retain independent pins and no pending faults")
        record["both_mapped"] = live
        create_gate(guest, go)
        if mode == "exact":
            require(receipt_from(guest, "F22_MULTI_LEFT_RELEASED", start) == (client, 1),
                    "exact left unmap or immediate address reuse failed")
            wait_for(guest, left, "exited")
        else:
            require(receipt_from(guest, "F22_MULTI_BEFORE_LOSS", start) == (client, 1),
                    "client did not verify the intended resident page before loss")
            first_supplier = left if mode == "warm_loss" else right
            guest.expect(f"F22_MULTI_SUPPLIED {first_supplier} 0".encode(), start=start, timeout=10)
            command(guest, f"kill {left}", b"kill: accepted")
            wait_for(guest, left, "killed")
        record["only_right_provider"] = only_right_remains(guest, before)
        create_gate(guest, resume)
        if mode == "exact":
            wait_for(guest, client, "exited")
        else:
            wait_for(guest, client, "faulted", ADDRESS + 2 * PAGE)
        wait_for(guest, right, "exited")

    output = bytes(guest.output[start:])
    require(b"F22_PAGER_FAIL" not in output, f"guest fixture failure: {output[-4000:]!r}")
    supplied = marker_rows(output, "F22_MULTI_SUPPLIED")
    left_pages = [page for owner, page in supplied if owner == left]
    right_pages = [page for owner, page in supplied if owner == right]
    require(all(owner in (left, right) for owner, _ in supplied), "fault served by another provider")
    expected_left = [0] if mode in ("exact", "warm_loss") else []
    expected_right = [] if mode == "old" else [0, 2]
    require(left_pages == expected_left and right_pages == expected_right,
            f"fault routing differs from expected order for each provider: {supplied!r}")
    done = marker_rows(output, "F22_MULTI_PROVIDER_DONE")
    expected_done = {left: len(expected_left), right: 2} if mode == "exact" else (
        {left: 0} if mode == "old" else {right: 2})
    require(len(done) == len(expected_done) and dict(done) == expected_done,
            "provider release and inode truncation receipts do not match outcomes")
    if mode == "exact":
        require(marker_rows(output, "F22_MULTI_CLIENT_DONE") == [(client, 2)],
                "client did not reclaim both mappings")
    if mode in ("warm_loss", "cold_loss"):
        pages = 3 if mode == "warm_loss" else 2
        require(marker_rows(output, "F22_MULTI_AFTER_LOSS") == [(client, pages)],
                "surviving pages and live right provider were not verified before cold failure")
    record.update(left_pages=left_pages, right_pages=right_pages,
                  after=assert_reclaimed(guest, before), status="passed")


def run_guest(system, output, binaries, modes, report):
    with tempfile.TemporaryDirectory(prefix="xos_multi_file_pager_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        transfer(disk, "import", CLIENT, binaries[0])
        transfer(disk, "import", SERVICE, binaries[1])
        seeds = []
        for side, mask in (("left", 0x53), ("right", 0xD7)):
            path = folder / (side + ".bin")
            path.write_bytes(bytes(((((i * 37) ^ (i // 31)) + 9) & 255) ^ mask
                                   for i in range(2 * PAGE + 37)))
            seeds.append(path)
        report["inputs"]["files"] = {path.name: sha(path) for path in seeds}
        paths = []
        for index in range(len(modes)):
            left, right = f"/l{index}.bin", f"/r{index}.bin"
            transfer(disk, "import", left, seeds[0])
            transfer(disk, "import", right, seeds[1])
            paths.append((left, right, f"/m{index}go", f"/m{index}resume"))

        guest = Guest(system / "xos-install.iso", "f22_multi_file_pager", work_disk=disk, iso=True,
                      log_dir=output, qmp_enabled=False)
        try:
            report["qemu_version"] = subprocess.check_output(
                [guest.command[0], "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_command"] = [
                argument.replace(str(system), "${SYSTEM}").replace(str(disk), "${WORK_DISK}")
                for argument in ["${QEMU}", *guest.command[1:]]
            ]
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            for mode, case_paths in zip(modes, paths, strict=True):
                record = {}
                report["cases"].append(record)
                run_case(guest, mode, case_paths, record)
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT,
                        help="source snapshot recorded by the selected system manifest")
    parser.add_argument("--output", type=Path, required=True)
    cases = parser.add_mutually_exclusive_group()
    cases.add_argument("--case", action="append", choices=MODES, help="run only the selected case; repeatable")
    cases.add_argument("--expect-single-mapping", action="store_true",
                       help="compare with the earlier kernel that rejects the second mapping")
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output), "output overlaps the built system")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "cases": []}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require(not manifest.get("vm1_probe"), "multi-pager gate requires the ordinary kernel")
        source_hashes = {path.relative_to(ROOT).as_posix(): sha(path) for path in SOURCES}
        report["inputs"] = {
            "build_id": manifest["build_id"],
            "system_manifest_sha256": sha(system / "manifest.json"),
            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"),
            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"],
            "fixtures": source_hashes,
        }
        binaries = [compile_probe(system, output, source) for source in SOURCES[:2]]
        report["inputs"]["binaries"] = {binary.name: sha(binary) for binary in binaries}
        modes = ("old",) if args.expect_single_mapping else (args.case or MODES)
        run_guest(system, output, binaries, modes, report)
        require(bind_system(system, args.system_source.resolve()) == manifest and all(sha(ROOT / name) == digest
                for name, digest in source_hashes.items()), "input identity changed during the run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 independent file mappings")


if __name__ == "__main__":
    main()
