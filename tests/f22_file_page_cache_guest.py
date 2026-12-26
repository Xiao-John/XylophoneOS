#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the native Files page provider and cache through real CPU faults."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f22_file_pager_guest import ADDRESS, PAGE, assert_reclaimed, create_gate, receipt_from, require, sample, wait_for
from make_work_disk import make_image
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, relative_file, sha, write_report
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


MODES = ("keys", "fifo", "lost_provider", "wrong_helper", "no_create")
HELPER_ARTIFACT = "user_file_page_cache.image.elf"
HELPER_PATH = "/usr/bin/file_page_cache"
PROBE_PATH = "/bin/file_cache_probe.elf"
PROBE_SOURCE = "tests/fixtures/file_pager/file_page_cache_guest.cpp"
INPUT_FILES = (
    PROBE_SOURCE, "tests/fixtures/vm2/file_pager_fixture.hpp", "tests/f22_file_pager_guest.py",
    "tests/f20_files_resource_observation_guest.py", "tests/f20_ipc_resource_guest.py",
    "tests/boot_smoke.py", "tests/task_smoke.py", "tests/process_smoke.py", "tests/shell_launch_support.py",
    "tests/kernel_smoke.py", "config/toolchain.json", "scripts/toolchain.py", "scripts/seed_preflight.py",
    "scripts/run_qemu.py", "scripts/make_work_disk.py", "scripts/work_disk.py", "scripts/work_disk_host.cpp",
    Path(__file__).resolve().relative_to(ROOT).as_posix(),
)
LIVE = {"keys": (4, 2), "fifo": (2, 1), "lost_provider": (1, 1)}
STAGES = {
    "keys": ("mapped", "first", "shared_key", "short_slice", "second_inode", "eof_tail", "after_unmap",
             "after_lease_retire"),
    "fifo": ("mapped", "overflow", "latest_hit", "evicted_refill"),
    "lost_provider": ("mapped", "warm"),
}


def build_probe(system, output, compiler):
    sdk = system / "sdk"
    obj = output / "file_cache_probe.o"
    elf = output / "file_cache_probe.elf"
    with (output / "compile.log").open("w") as log:
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, "-I", str(sdk / "include"),
                        "-c", str(ROOT / PROBE_SOURCE), "-o", str(obj)],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run([compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
                        "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
                        "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"), str(obj),
                        "-Wl,--start-group", str(sdk / "lib/libxos.a"), str(sdk / "lib/libxos_loader.a"),
                        "-Wl,--end-group", "-o", str(elf)],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    return elf


def device_state(guest, baseline, mappings, pins, tasks):
    expected_ipc = baseline["ipc"].copy()
    # One non-pager endpoint publishes provider statistics via its wait set.
    has_provider = int(mappings != 0)
    expected_ipc[0] += mappings + has_provider
    expected_ipc[4] += has_provider
    for _ in range(10):
        state = sample(guest)
        if (state["ipc"] == expected_ipc and state["ipc_details"] == baseline["ipc_details"] and
                state["files"]["pinned"] == baseline["files"]["pinned"] + pins and
                state["guest"][1] == baseline["guest"][1] + tasks):
            return state
        pump(guest, 0.1)
    raise AssertionError(f"unexpected live Files, IPC and task observations: {state!r}")


def stats_rows(output):
    rows = re.findall(rb"F22_CACHE_STATS ([a-z_]+)((?: [0-9]+){5})\r?$", output, re.M)
    names = ("hits", "misses", "fills", "evictions", "resident_pages")
    return [(stage.decode(), dict(zip(names, map(int, values.split()), strict=True))) for stage, values in rows]


def run_case(guest, mode, paths, helper_sha, helper_size, record):
    origin, second, substitute, moved, go, resume = paths
    before = sample(guest)
    start = len(guest.output)
    verb = "spawn-file" if mode == "no_create" else "spawn-command"
    record.update(status="failed", mode=mode, launch_entry=verb, before=before)
    reply = command(guest, f"{verb} {PROBE_PATH} {mode} {helper_sha} {helper_size} "
                    f"{origin} {second} {go} {resume} {moved}", b"xsh> ", timeout=30)
    matches = re.findall(rb"\[loader\] started pid=([0-9]+)", reply)
    require(len(matches) == 1, f"missing probe PID: {reply[-2500:]!r}")
    client = int(matches[0])
    record["client_pid"] = client
    if mode in LIVE:
        mappings, pins = LIVE[mode]
        provider, count = receipt_from(guest, "F22_CACHE_MAPPED", start)
        require(provider != client and provider > 0 and count == mappings, "wrong provider setup receipt")
        record["provider_pid"] = provider
        if mode == "keys":
            require(receipt_from(guest, "F22_CACHE_ROLLBACK", start) == (client, 1), "mapping rollback absent")
            command(guest, f"mv {origin} {moved}", b"[files] renamed")
            command(guest, f"mv {substitute} {origin}", b"[files] renamed")
        record["mapped"] = device_state(guest, before, mappings, pins, 2)
        create_gate(guest, go)
        if mode == "keys":
            require(receipt_from(guest, "F22_CACHE_RETIRED", start) == (provider, 2), "lease-retirement receipt absent")
            record["independent_lease_retired"] = device_state(guest, before, 2, 1, 2)
            create_gate(guest, resume)
        if mode == "lost_provider":
            require(receipt_from(guest, "F22_CACHE_WARM", start) == (client, 1), "wrong warm page receipt")
            record["before_provider_kill"] = device_state(guest, before, mappings, pins, 2)
            command(guest, f"kill {provider}", b"kill: accepted")
            record["after_provider_kill"] = device_state(guest, before, 0, 0, 1)
            create_gate(guest, resume)
            record["exit"] = {"outcome": "faulted", "code": wait_for(guest, client, "faulted", ADDRESS + PAGE),
                              "vector": 14, "address": ADDRESS + PAGE}
            require(receipt_from(guest, "F22_CACHE_SURVIVED", start) == (client, 1),
                    "warm page was not verified after provider teardown")
        else:
            record["exit"] = {"outcome": "exited", "code": wait_for(guest, client, "exited")}
            require(receipt_from(guest, "F22_CACHE_DONE", start) == (client, mappings),
                    "missing completed cache reclamation receipt")
    else:
        record["exit"] = {"outcome": "exited", "code": wait_for(guest, client, "exited")}
        require(receipt_from(guest, "F22_CACHE_REJECTED", start) == (client, 1 if mode == "wrong_helper" else 2),
                "missing exact admission rejection receipt")
    output = bytes(guest.output[start:])
    require(b"F22_PAGER_FAIL" not in output, f"probe failed: {output[-3000:]!r}")
    counters = stats_rows(output)
    require(tuple(stage for stage, _ in counters) == STAGES.get(mode, ()), "cache stats receipt sequence differs")
    record.update(cache=dict(counters), after=assert_reclaimed(guest, before), status="passed")


def seed_bytes(length, mask):
    return bytes(((((i * 37) ^ (i // 31)) + 9) & 255) ^ mask for i in range(length))


def run_guest(system, output, helper, probe, modes, report):
    with tempfile.TemporaryDirectory(prefix="xos_file_page_cache_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        for directory in ("/bin", "/usr", "/usr/bin"):
            transfer(disk, "mkdir", directory)
        transfer(disk, "import", HELPER_PATH, helper)
        transfer(disk, "import", PROBE_PATH, probe)
        seeds = folder / "first.bin", folder / "second.bin", folder / "replacement.bin", folder / "fifo.bin"
        seeds[0].write_bytes(seed_bytes(3 * PAGE + 73, 0x53))
        seeds[1].write_bytes(seed_bytes(3 * PAGE + 73, 0xd7))
        seeds[2].write_bytes(b"replacement file")
        seeds[3].write_bytes(seed_bytes(12 * PAGE + 73, 0x53))
        seed_hashes = {path.name: sha(path) for path in seeds}
        report["inputs"]["seed_sha256"] = seed_hashes
        paths = []
        for index, mode in enumerate(modes):
            origin, second, substitute, moved = (f"/c{index}{leaf}.bin" for leaf in ("a", "b", "r", "m"))
            transfer(disk, "import", origin, seeds[3] if mode == "fifo" else seeds[0])
            if mode == "keys":
                transfer(disk, "import", second, seeds[1])
                transfer(disk, "import", substitute, seeds[2])
            paths.append((origin, second, substitute, moved, f"/c{index}go", f"/c{index}resume"))
        report["inputs"]["initial_work_disk_sha256"] = sha(disk)

        guest = Guest(system / "xos-install.iso", "f22_file_page_cache", work_disk=disk,
                      iso=True, log_dir=output, qmp_enabled=False)
        try:
            qemu = guest.command[0]
            report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_sha256"] = sha(qemu)
            report["qemu_command"] = ["${QEMU}", *(argument.replace(str(system), "${SYSTEM}")
                .replace(str(folder), "${GUEST_SCRATCH}").replace(str(output), "${OUTPUT}")
                for argument in guest.command[1:])]
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            for mode, case_paths in zip(modes, paths, strict=True):
                record = {}
                report["cases"].append(record)
                run_case(guest, mode, case_paths, report["inputs"]["helper_sha256"], helper.stat().st_size, record)
            require(all(sha(path) == seed_hashes[path.name] for path in seeds), "fixture bytes changed during the run")
            require(sha(qemu) == report["qemu_sha256"], "QEMU bytes changed during the run")
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT, help="source snapshot bound by the system manifest")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=MODES, help="run only the selected case; repeatable")
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(output != system and not system.is_relative_to(output), "output overlaps the built system")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "scope": "ordinary native Xsh, retained Files-backed read-only pager cache",
              "cases": []}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require(not manifest.get("vm1_probe"), "the page-cache gate requires the ordinary kernel")
        source_hashes = {name: sha(ROOT / name) for name in INPUT_FILES}
        helper = relative_file(system, HELPER_ARTIFACT)
        compiler = tool("g++")
        compiler_sha = sha(compiler)
        probe = build_probe(system, output, compiler)
        report["inputs"] = {"build_id": manifest["build_id"], "system_manifest_sha256": sha(system / "manifest.json"),
                            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"),
                            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"],
                            "helper_sha256": manifest["artifacts"][HELPER_ARTIFACT]["sha256"],
                            "helper_bytes": helper.stat().st_size, "probe_sha256": sha(probe),
                            "fixture_sha256": source_hashes, "compiler_sha256": compiler_sha,
                            "compiler_version": subprocess.check_output([compiler, "--version"], text=True,
                                                                        timeout=10).splitlines()[0]}
        require(not args.case or len(set(args.case)) == len(args.case), "each requested case must be unique")
        run_guest(system, output, helper, probe, args.case or MODES, report)
        require(bind_system(system, args.system_source.resolve()) == manifest and sha(probe) == report["inputs"]["probe_sha256"]
                and sha(compiler) == compiler_sha and all(sha(ROOT / name) == value for name, value in source_hashes.items()),
                "system, test binary or source identity changed during the run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 native retained file page cache")


if __name__ == "__main__":
    main()
