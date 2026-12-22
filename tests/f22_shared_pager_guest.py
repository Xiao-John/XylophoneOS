#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise two native consumers with one shared immutable Files page."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f22_file_pager_guest import ADDRESS, PAGE, assert_reclaimed, compile_probe, create_gate, receipt_from, require, sample, spawn, wait_for
from make_work_disk import make_image
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from work_disk import transfer


MODES = ("shared", "legacy", "loss", "permissions", "quota")
PAIRED = ("shared", "legacy")
CLIENT = "/bin/shared_pager_client.elf"
PROVIDER = "/bin/shared_pager_service.elf"
FIXTURES = ("tests/fixtures/vm2/shared_pager_client.cpp", "tests/fixtures/vm2/shared_pager_service.cpp")
SOURCES = (*FIXTURES, "tests/fixtures/vm2/shared_pager_fixture.hpp", "tests/fixtures/vm2/file_pager_fixture.hpp",
           "tests/f22_file_pager_guest.py", "tests/f20_files_resource_observation_guest.py",
           "tests/f20_ipc_resource_guest.py", "tests/boot_smoke.py", "tests/kernel_smoke.py", "tests/task_smoke.py",
           "tests/process_smoke.py", "tests/shell_launch_support.py", "scripts/seed_preflight.py",
           "scripts/toolchain.py", "config/toolchain.json", "scripts/run_qemu.py", "scripts/make_work_disk.py",
           "scripts/work_disk.py", "scripts/work_disk_host.cpp", Path(__file__).resolve().relative_to(ROOT).as_posix())
SAMPLES = ("BASE", "BACKING", "A", "B", "GRANT_RELEASED", "A_UNMAPPED", "B_UNMAPPED")
UNIQUE_DELTA = {"shared": [0, 1, 1, 1, 1, 1, 0], "legacy": [0, 1, 2, 3, 2, 1, 0]}


def device_state(guest, baseline, *, endpoints, grants, pins, tasks):
    pools = baseline["ipc"].copy()
    pools[0] += endpoints
    pools[6] += grants
    details = baseline["ipc_details"].copy()
    details[2] += grants  # Each grant in this fixture has exactly one backing page.
    for _ in range(10):
        state = sample(guest)
        if (state["ipc"] == pools and state["ipc_details"] == details and
                state["files"]["pinned"] == baseline["files"]["pinned"] + pins and
                state["guest"][1] == baseline["guest"][1] + tasks):
            return state
        pump(guest, 0.1)
    raise AssertionError(f"wrong shared pager resource lifetime: {state!r}")


def receipt_for(guest, marker, start, expected):
    observed = receipt_from(guest, marker, start)
    require(observed == expected, f"wrong {marker}: {observed!r}")


def fault(guest, pid, virtual, start, execute=None):
    code = wait_for(guest, pid, "faulted", virtual)
    rows = re.findall(fr"\[task\] event=fault pid={pid} vector=14 rip=(0x[0-9a-f]+) cr2=(0x[0-9a-f]+) "
                      .encode(), bytes(guest.output[start:]))
    require(len(rows) == 1, f"missing CPU fault trace for PID {pid}")
    rip, cr2 = (int(value, 16) for value in rows[0])
    require(cr2 == virtual and (execute is None or (rip == virtual) == execute), "wrong faulting instruction")
    return {"outcome": "faulted", "code": code, "vector": 14, "address": cr2, "instruction": rip}


def collect_unique(guest, start, provider, mode, diagnostic):
    if not diagnostic:
        require(b"F22_SHARED_UNIQUE_" not in bytes(guest.output[start:]), "ordinary run used a private query")
        return None
    phases = SAMPLES if mode in PAIRED else SAMPLES[:5]
    counts = []
    for phase in phases:
        owner, count = receipt_from(guest, "F22_SHARED_UNIQUE_" + phase, start)
        require(owner == provider and count > 0, "private aggregate is not from the provider")
        counts.append(count)
    deltas = [count - counts[0] for count in counts]
    expected = UNIQUE_DELTA.get(mode, UNIQUE_DELTA["shared"][:5])
    require(deltas == expected, f"{mode}: unique pages differ, {deltas!r} != {expected!r}")
    return [{"phase": phase.lower(), "unique_user_pages": count, "delta": delta}
            for phase, count, delta in zip(phases, counts, deltas, strict=True)]


def run_case(guest, mode, source, prefix, diagnostic, record):
    baseline = sample(guest)
    start = len(guest.output)
    exits = {}
    record.update(mode=mode, status="failed", before=baseline, exits=exits)
    provider = spawn(guest, PROVIDER, [mode, source, prefix, "probe" if diagnostic else "ordinary"])
    consumers = []
    for side in ("A", "B"):
        reported, endpoint = receipt_from(guest, "F22_SHARED_READY_" + side, start)
        require(reported == provider and endpoint > 0, "provider did not own both pager endpoints")
        pid = spawn(guest, CLIENT, [mode, side.lower(), str(provider), str(endpoint), prefix])
        receipt_for(guest, "F22_SHARED_MAPPED_" + side, start, (pid, 0))
        consumers.append(pid)
    first, second = consumers
    require(len({provider, first, second}) == 3, "consumer and provider identities must be independent")
    record.update(provider_pid=provider, consumer_pids=consumers)
    foreign = int(mode in PAIRED)
    record["mapped"] = device_state(guest, baseline, endpoints=2, grants=foreign, pins=1, tasks=3)
    create_gate(guest, prefix + "g")
    receipt_for(guest, "F22_SHARED_WARM_A", start, (first, 1))
    receipt_for(guest, "F22_SHARED_WARM_B", start, (second, 1))
    if diagnostic:
        receipt_from(guest, "F22_SHARED_UNIQUE_B", start)
    if mode == "shared":
        receipt_for(guest, "F22_SHARED_NEGATIVES", start, (provider, 4))
    record["warm"] = device_state(guest, baseline, endpoints=2, grants=foreign + 1, pins=1, tasks=3)
    create_gate(guest, prefix + "r")
    receipt_for(guest, "F22_SHARED_GRANT_RELEASED", start, (provider, 1))
    record["grant_released"] = device_state(guest, baseline, endpoints=2, grants=foreign, pins=1, tasks=3)

    if mode == "loss":
        command(guest, f"kill {provider}", b"kill: accepted")
        exits["provider"] = {"outcome": "killed", "code": wait_for(guest, provider, "killed")}
        record["provider_reclaimed"] = device_state(guest, baseline, endpoints=0, grants=0, pins=0, tasks=2)
    create_gate(guest, prefix + "x")
    receipt_for(guest, "F22_SHARED_SURVIVED_A", start, (first, 1))
    if mode in PAIRED:
        receipt_for(guest, "F22_SHARED_UNMAPPED_A", start, (first, 0))
        record["first_unmapped"] = device_state(guest, baseline, endpoints=1, grants=foreign, pins=1, tasks=3)
        create_gate(guest, prefix + "u")
        receipt_for(guest, "F22_SHARED_AFTER_A", start, (provider, 1))
    else:
        if mode == "quota":
            receipt_for(guest, "F22_SHARED_QUOTA_DENIED", start, (provider, 1))
            used, limit = receipt_from(guest, "F22_SHARED_QUOTA_USED", start)
            require(used == limit and used > 0 and record["grant_released"]["guest"][0] > 32,
                    "quota denial must follow one charged leaf with physical headroom")
            record["consumer_page_budget"] = {"usage": used, "limit": limit}
        first_virtual = ADDRESS + 2 * PAGE if mode == "permissions" else ADDRESS
        exits["first"] = fault(guest, first, first_virtual, start, False if mode == "permissions" else None)

    create_gate(guest, prefix + "y")
    receipt_for(guest, "F22_SHARED_SURVIVED_B", start, (second, 1))
    if mode == "permissions":
        exits["second"] = fault(guest, second, ADDRESS + 18 * PAGE, start, True)
    else:
        receipt_for(guest, "F22_SHARED_UNMAPPED_B", start, (second, 0))
        if mode in PAIRED:
            record["second_unmapped"] = device_state(guest, baseline, endpoints=0, grants=foreign, pins=1, tasks=3)
            create_gate(guest, prefix + "v")
            receipt_for(guest, "F22_SHARED_AFTER_B", start, (provider, 0))

    unique = collect_unique(guest, start, provider, mode, diagnostic)
    if unique is not None:
        record["private_unique_user_pages"] = unique
    create_gate(guest, prefix + "z")
    if "first" not in exits:
        exits["first"] = {"outcome": "exited", "code": wait_for(guest, first, "exited")}
    if "second" not in exits:
        exits["second"] = {"outcome": "exited", "code": wait_for(guest, second, "exited")}
    if "provider" not in exits:
        exits["provider"] = {"outcome": "exited", "code": wait_for(guest, provider, "exited")}
        receipt_for(guest, "F22_SHARED_PROVIDER_DONE", start, (provider, 0))
    require(b"F22_PAGER_FAIL" not in bytes(guest.output[start:]), "shared pager fixture failed")
    record.update(after=assert_reclaimed(guest, baseline), status="passed")


def run_guest(system, output, binaries, modes, diagnostic, report):
    with tempfile.TemporaryDirectory(prefix="xos_shared_pager_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        for virtual, artifact in zip((CLIENT, PROVIDER), binaries, strict=True):
            transfer(disk, "import", virtual, artifact)
        source = folder / "source.bin"
        source.write_bytes(bytes((((index * 37) ^ (index // 31)) + 9) & 255 for index in range(2 * PAGE + 37)))
        names = []
        for index in range(len(modes)):
            name = f"/shared{index}.bin"
            transfer(disk, "import", name, source)
            names.append(name)
        report["inputs"]["file_sha256"] = sha(source)
        report["inputs"]["initial_work_disk_sha256"] = sha(disk)
        guest = Guest(system / "xos-install.iso", "f22_shared_pager", work_disk=disk, iso=True,
                      log_dir=output, qmp_enabled=False)
        try:
            qemu = guest.command[0]
            report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_sha256"] = sha(qemu)
            report["qemu_command"] = ["${QEMU}", *(argument.replace(str(system), "${SYSTEM}")
                .replace(str(folder), "${GUEST_SCRATCH}").replace(str(output), "${OUTPUT}")
                for argument in guest.command[1:])]
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            for index, (mode, name) in enumerate(zip(modes, names, strict=True)):
                record = {}
                report["cases"].append(record)
                run_case(guest, mode, name, f"/s{index}", diagnostic, record)
            require(sha(source) == report["inputs"]["file_sha256"] and sha(qemu) == report["qemu_sha256"],
                    "guest input or QEMU bytes changed during the run")
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT, help="source snapshot recorded by the system manifest")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=MODES, help="run selected cases; repeatable")
    parser.add_argument("--private-probe", action="store_true",
                        help="bind a VM1/COW1 test image and collect aggregate physical page counts")
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(output != system and not output.is_relative_to(system) and not system.is_relative_to(output),
            "output overlaps the built system")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "entry": "ordinary native Xsh spawn-file", "cases": [],
              "physical_observation": "private_aggregate" if args.private_probe else "not_sampled"}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require(bool(manifest.get("vm1_probe")) == args.private_probe and
                bool(manifest.get("cow1_probe")) == args.private_probe, "the selected kernel does not match the profile")
        sources = {name: sha(ROOT / name) for name in SOURCES}
        binaries = [compile_probe(system, output, ROOT / name) for name in FIXTURES]
        binary_hashes = {artifact.name: sha(artifact) for artifact in binaries}
        report["inputs"] = {"system_manifest_sha256": sha(system / "manifest.json"), "build_id": manifest["build_id"],
                            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"), "fixtures": sources,
                            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"], "binaries": binary_hashes}
        modes = args.case or (PAIRED if args.private_probe else MODES)
        require(len(set(modes)) == len(modes), "each case must be unique")
        run_guest(system, output, binaries, modes, args.private_probe, report)
        require(bind_system(system, args.system_source.resolve()) == manifest and
                all(sha(ROOT / name) == value for name, value in sources.items()) and
                all(sha(artifact) == binary_hashes[artifact.name] for artifact in binaries),
                "system, source or probe ELF identity changed during the run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 immutable shared file pages")


if __name__ == "__main__":
    main()
