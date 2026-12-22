#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify 512 distinct Files objects across independent Xsh clients."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from boot_smoke import Guest
from f20_files_resource_observation_guest import operator_sample
from f23_files_capacity_guest import require, marker, launch, wait, gate, reclaimed
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer
WORKER = "/files_objects_worker.elf"
SEEDS = {"victim.bin": b"truncate must preserve this", **{f"o{i:03d}.bin": b"object seed" for i in range(512)}}
SOURCE_NAMES = (
    "tests/fixtures/file_semantics/files_objects_worker.cpp", "tests/fixtures/file_semantics/files_capacity_fixture.hpp",
    "tests/f23_files_capacity_guest.py", "tests/f20_files_resource_observation_guest.py",
    "tests/boot_smoke.py", "tests/kernel_smoke.py", "tests/task_smoke.py", "tests/process_smoke.py",
    "tests/shell_launch_support.py", "scripts/seed_preflight.py", "scripts/toolchain.py",
    "config/toolchain.json", "scripts/make_work_disk.py", "scripts/work_disk.py",
    "scripts/work_disk_host.cpp", "scripts/run_qemu.py", "tests/f23_files_objects_guest.py",
)

def build_probe(system, output, compiler):
    sdk = system / "sdk"
    elf = output / "files_objects_worker.elf"
    source = ROOT / SOURCE_NAMES[0]
    invocation = [compiler, *COMMON_FLAGS, *X86_FLAGS, "-isystem", str(sdk / "include"), str(source),
                  "-nostdlib", "-static", "-no-pie",
                  "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
                  "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"),
                  "-Wl,--start-group", str(sdk / "lib/libxos.a"), "-Wl,--end-group", "-o", str(elf)]
    with (output / "compile.log").open("w") as stream:
        subprocess.run(invocation, stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=60)
    return elf

def sample(guest, baseline, sessions, handles, objects):
    expected = tuple(a + b for a, b in zip(baseline["used"], (sessions, handles, handles, objects)))
    for _ in range(20):
        actual = operator_sample(guest)
        if actual["used"] == expected:
            break
        pump(guest, 0.1)
    require(actual["used"] == expected, f"occupancy mismatch: {actual!r}, wanted {expected}")
    require(actual["closing"] == baseline["closing"] and actual["recovery_failed"] == 0, "closing/recovery drift")
    return actual

def object_case(guest, mode, index, result):
    before, initial = operator_sample(guest), resources(guest)
    require(before["used"][3] == 0, "fixture needs empty initial object pool")
    start = len(guest.output)
    prefixes = [f"/q{index}{role}" for role in "abp"]
    pids = []
    result.update(mode=mode, status="failed", before=before, resources_before=initial, pids=pids)
    for role, prefix in zip(("zero", "one", "peer"), prefixes):
        local = len(guest.output)
        pid = launch(guest, WORKER, [role, prefix, mode])
        require(marker(guest, "F23_OBJECTS_READY", local) == (pid, 0), "worker not ready")
        pids.append(pid)
    for number in range(2):
        local = len(guest.output)
        gate(guest, prefixes[number], "b")
        require(marker(guest, "F23_OBJECTS_HELD", local) == (pids[number], 256), "holder count")
    result["full"] = sample(guest, before, 3, 512, 512)
    require(result["full"]["used"][2] < result["full"]["limits"][2], "description pool must have headroom")
    local = len(guest.output)
    gate(guest, prefixes[2], "b")
    require(marker(guest, "F23_OBJECTS_SHARED", local) == (pids[2], 1), "shared existing inode")
    result["shared_inode_at_full"] = sample(guest, before, 3, 513, 512)
    gate(guest, prefixes[2], "c")
    require(marker(guest, "F23_OBJECTS_DENIED", local) == (pids[2], 513), "first denied object")
    result["refused_without_new_handle"] = sample(guest, before, 3, 512, 512)
    local = len(guest.output)
    gate(guest, prefixes[0], "r")
    require(marker(guest, "F23_OBJECTS_RELEASED", local) == (pids[0], 255), "single release")
    result["one_free"] = sample(guest, before, 3, 511, 511)
    gate(guest, prefixes[2], "r")
    require(marker(guest, "F23_OBJECTS_RECOVERED", local) == (pids[2], len(SEEDS["victim.bin"])), "victim data preserved")
    result["retry_in_independent_process"] = sample(guest, before, 3, 512, 512)
    gate(guest, prefixes[2], "u")
    require(marker(guest, "F23_OBJECTS_PEER_FREE", local) == (pids[2], 0), "peer release")
    result["peer_released"] = sample(guest, before, 3, 511, 511)
    gate(guest, prefixes[0], "u")
    require(marker(guest, "F23_OBJECTS_REFILLED", local) == (pids[0], 256), "holder refill")
    result["refilled"] = sample(guest, before, 3, 512, 512)
    for prefix, pid in zip(prefixes, pids):
        gate(guest, prefix, "z")
        wait(guest, pid)
    result["reclaimed"] = reclaimed(guest, before, initial)
    require(b"F23_FILES_FAIL" not in guest.output[start:], "fixture failure")
    result["status"] = "passed"

def run_guest(system, output, binary, report):
    with tempfile.TemporaryDirectory(prefix="xos_f23_objects_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        create_fat32(disk, 512)
        transfer(disk, "import", WORKER, binary)
        for name, data in SEEDS.items():
            seed = folder / "seed.bin"
            seed.write_bytes(data)
            transfer(disk, "import", "/" + name, seed)
        report["inputs"]["initial_work_disk_sha256"] = sha(disk)
        guest = Guest(system / "xos-install.iso", "f23_files_objects", log_dir=output,
                      work_disk=disk, iso=True, qmp_enabled=False)
        try:
            qemu = guest.command[0]
            report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_sha256"] = sha(qemu)
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            live = operator_sample(guest)
            require(live["limits"][3] == 512 and live["limits"][2] == 1024, f"wrong live capacity: {live}")
            report["initial_files"] = live
            for index, mode in enumerate(("clean", "exit")):
                case = {}
                report["cases"].append(case)
                object_case(guest, mode, index, case)
            command(guest, "sync", b"[files] sync=ok")
        finally:
            guest.close()
        verified = {}
        for name in ("victim.bin", "o000.bin", "o255.bin", "o511.bin"):
            target = folder / ("verified_" + name)
            transfer(disk, "export", "/" + name, target)
            require(target.read_bytes() == SEEDS[name], f"offline content mismatch: {name}")
            verified[name] = sha(target)
        report["offline_contents"] = verified

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(output != system and not output.is_relative_to(system) and not system.is_relative_to(output), "output overlap")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "scope": "native Files global object saturation", "cases": []}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        policy = manifest["resource_capacity"]
        sdk = system / "sdk/manifest.json"
        require(policy == json.loads(sdk.read_text())["resource_capacity"] and policy["descriptors"] == 256 and
                policy["file_handles_per_session"] == 288 and policy["file_objects_system"] == 512 and
                policy["file_descriptions_system"] == 1024, "wrong independent profile")
        hashes = {name: sha(ROOT / name) for name in SOURCE_NAMES}
        compiler = tool("g++")
        compiler_sha = sha(compiler)
        binary = build_probe(system, output, compiler)
        binary_sha = sha(binary)
        report["inputs"] = {"build_id": manifest["build_id"], "configuration": policy,
                            "system_manifest_sha256": sha(system / "manifest.json"), "sdk_manifest_sha256": sha(sdk),
                            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"], "fixtures": hashes,
                            "compiler_sha256": compiler_sha, "binary_sha256": binary_sha,
                            "compiler_version": subprocess.check_output([compiler, "--version"], text=True, timeout=10).splitlines()[0]}
        run_guest(system, output, binary, report)
        require(bind_system(system, args.system_source.resolve()) == manifest and sha(compiler) == compiler_sha and
                all(sha(ROOT / name) == digest for name, digest in hashes.items()) and sha(binary) == binary_sha, "inputs changed")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as exc:
        report["error"] = str(exc)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F23 Files objects512 across independent clients")
if __name__ == "__main__":
    main()
