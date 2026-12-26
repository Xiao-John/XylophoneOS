#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Distinguish VM2 tree-budget denial from physical exhaustion in a bound guest."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import boot_smoke
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, check_result, sha, write_report
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


SOURCE = ROOT / "tests/fixtures/vm2/pressure_probe.cpp"
GUEST_PATH = "/bin/vm_pressure.elf"
TIMEOUT = 90
SAMPLE = re.compile(rb"^F21_VM ([a-z_]+) pid=(\d+) free=(\d+) owned=(\d+) domain=(\d+)\r?$", re.M)
PRESSURE = re.compile(
    rb"^\[vm2-pressure\] pid=(\d+) operation=(\d+) cause=([a-z_]+) free_pages=(\d+) domain=(\d+)\r?$",
    re.M,
)


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def compile_probe(system, output):
    sdk = system / "sdk"
    compiler = tool("g++")
    obj, elf = output / "probe.o", output / "probe.elf"
    subprocess.run(
        [compiler, *COMMON_FLAGS, *X86_FLAGS, "-I", str(sdk / "include"), "-c", str(SOURCE), "-o", str(obj)],
        check=True,
        timeout=60,
    )
    subprocess.run(
        [compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
         "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
         "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"), str(obj), str(sdk / "lib/libxos.a"), "-o", str(elf)],
        check=True,
        timeout=60,
    )
    obj.unlink()
    return elf


def parse_sample(output, stage, pid):
    rows = SAMPLE.findall(output)
    matching = [dict(zip(("free", "owned", "domain"), map(int, row[2:]), strict=True))
                for row in rows if row[0] == stage.encode() and int(row[1]) == pid]
    require(len(matching) == 1, f"missing or repeated {stage} sample for PID {pid}")
    return matching[0]


def loaded_pid(output):
    matches = re.findall(rb"\[loader\] started pid=(\d+)", output)
    require(len(matches) == 1, f"missing or repeated loader PID: {output[-2000:]!r}")
    return int(matches[0])


def probe(guest, mode):
    output = command(guest, f"exec-file {GUEST_PATH} {mode}", b"xsh> ", timeout=TIMEOUT)
    check_result(output, 0)
    require(b"F21_VM_FAIL" not in output, f"{mode} assertion failed: {output[-2000:]!r}")
    pid = loaded_pid(output)
    require(re.search(fr"\[wait\] pid={pid} kind=exited code=0\r?\n".encode(), output),
            f"missing exit result for PID {pid}")
    parse_sample(output, "pass", pid)
    return output, pid


def rejection(output, pid):
    records = PRESSURE.findall(output)
    require(len(records) == output.count(b"[vm2-pressure]") == 1,
            f"expected one complete VM2 pressure record: {output[-2000:]!r}")
    record_pid, operation, cause, free, domain = records[0]
    require(int(record_pid) == pid and int(operation) == 2,
            f"VM2 pressure record refers to another request: {records[0]!r}")
    return {"operation": int(operation), "cause": cause.decode(), "free": int(free), "domain": int(domain)}


def pressure_case(guest, mode, receipt, peer=None):
    output, pid = probe(guest, mode)
    before = parse_sample(output, f"{mode}_before", pid)
    rollback = parse_sample(output, f"{mode}_rollback", pid)
    recovered = parse_sample(output, f"{mode}_recovered", pid)
    pressure = rejection(output, pid)
    require(before == rollback, f"{mode} did not restore the initial page counts")
    if mode == "budget":
        require(pressure["cause"] == "tree_budget"
                and pressure["domain"] == before["domain"] == recovered["domain"] > 0
                and 0 < pressure["free"] < before["free"]
                and recovered["owned"] == before["owned"] + 2,
                "tree budget did not reject with free physical pages and return two credits")
    else:
        require(pressure["cause"] in ("physical_data", "physical_table")
                and pressure["domain"] == before["domain"] == recovered["domain"] == 0
                and 0 == pressure["free"] < before["free"] <= 512,
                "physical exhaustion did not reach the allocator at zero pages")
        observed = parse_sample(output, "peer_pressure", peer)
        require(0 < observed["free"] <= 512, "peer did not observe live physical pressure")
        receipt.update(peer_pid=peer, peer_observation=observed)
    receipt.update(pid=pid, before=before, rejection=pressure, rollback=rollback, recovered=recovered)


def start_peer(guest, mode):
    start = len(guest.output)
    spawned = command(guest, f"spawn-file {GUEST_PATH} {mode}", b"[loader] started pid=", timeout=TIMEOUT)
    pid = loaded_pid(spawned)
    marker = f"F21_VM peer_ready pid={pid} ".encode()
    guest.expect(marker, start=start, timeout=10)
    guest.expect(b"\n", start=guest.output.index(marker, start), timeout=10)
    return pid


def stop_peer(guest, pid):
    command(guest, f"kill {pid}", b"kill: accepted")
    command(guest, f"wait {pid}", f"[wait] pid={pid} kind=killed".encode())


def zero_page_case(guest, mode, receipt):
    peer = start_peer(guest, "release_peer")
    output, pid = probe(guest, mode)
    full = parse_sample(output, "release_full", pid)
    observed = parse_sample(output, "peer_zero", peer)
    recovered = parse_sample(output, "release_recovered", pid)
    require(full["free"] == observed["free"] == 0
            and recovered["free"] == full["owned"] - recovered["owned"] == 64,
            "anonymous release did not return 64 pages from an observed zero-page state")
    require(b"[vm2-pressure]" not in output, "successful zero-page release reported resource denial")
    receipt.update(pid=pid, peer_pid=peer, before=full, peer_observation=observed, recovered=recovered)
    stop_peer(guest, peer)


def run_profile(system, disk, output, memory, modes, profile):
    original = boot_smoke.qemu_command

    def configured_qemu(*args, **kwargs):
        qemu = original(*args, **kwargs)
        qemu[qemu.index("-m") + 1] = f"{memory}M"
        require(qemu[qemu.index("-smp") + 1] == "1", "pressure run requires a single vCPU")
        return qemu

    name = modes[0]
    profile.update(name=name, memory_mib=memory, status="failed", checks=[])
    with patch.object(boot_smoke, "qemu_command", configured_qemu):
        guest = Guest(system / "xos-install.iso", name, work_disk=disk, iso=True,
                      log_dir=output, qmp_enabled=False)
    try:
        version = subprocess.check_output([guest.command[0], "--version"], text=True, timeout=10)
        profile["qemu_version"] = version.splitlines()[0]
        profile["qemu_command"] = [
            argument.replace(str(system), "${SYSTEM}").replace(str(disk), "${WORK_DISK}")
            for argument in ["${QEMU}", *guest.command[1:]]
        ]
        boot_guest(guest)
        baseline = resources(guest)
        profile["resources_before"] = baseline
        for mode in modes:
            receipt = {"mode": mode, "status": "failed"}
            profile["checks"].append(receipt)
            if mode == "budget":
                pressure_case(guest, mode, receipt)
            elif mode == "physical":
                peer = start_peer(guest, "peer")
                peer_baseline = resources(guest)
                pressure_case(guest, mode, receipt, peer)
                require(resources(guest) == peer_baseline, "pressure worker did not restore resources while peer was live")
                stop_peer(guest, peer)
            else:
                zero_page_case(guest, mode, receipt)
            after = resources(guest)
            receipt["resources_after"] = after
            require(after == baseline, f"{mode} did not reclaim physical pages, tasks and completions")
            receipt["status"] = "passed"
        profile["status"] = "passed"
    finally:
        guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--physical-memory-mib", type=int, default=64,
                        help="RAM for the physical and optional zero-page guests (48–128 MiB)")
    parser.add_argument("--require-zero-page-release", action="store_true",
                        help="also require live-process decommit and unmap from zero free pages")
    args = parser.parse_args()
    if not 48 <= args.physical_memory_mib <= 128:
        parser.error("--physical-memory-mib must be between 48 and 128")
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output),
            "output cannot contain or replace the system directory")
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), "use a fresh output directory")
    report = {"status": "failed", "profiles": [], "zero_page_release_requested": args.require_zero_page_release}
    try:
        manifest = bind_system(system)
        report["binding"] = {
            "build_id": manifest["build_id"],
            "system_manifest_sha256": sha(system / "manifest.json"),
            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"],
            "probe_source_sha256": sha(SOURCE),
            "runner_sha256": sha(Path(__file__).resolve()),
        }
        elf = compile_probe(system, output)
        report["binding"]["probe_sha256"] = sha(elf)
        with tempfile.TemporaryDirectory(prefix="xos_vm_pressure_") as temporary:
            disk = Path(temporary) / "work.img"
            create_fat32(disk, 512)
            transfer(disk, "mkdir", "/bin")
            transfer(disk, "import", GUEST_PATH, elf)
            profiles = [(256, ("budget",)), (args.physical_memory_mib, ("physical",))]
            if args.require_zero_page_release:
                profiles.append((args.physical_memory_mib, ("decommit", "unmap")))
            for memory, modes in profiles:
                profile = {}
                report["profiles"].append(profile)
                run_profile(system, disk, output, memory, modes, profile)
        require(bind_system(system) == manifest, "system identity changed during the run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F21 VM2 pressure guest")


if __name__ == "__main__":
    main()
