#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure independently selected native FD and Files session limits in Xsh."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f20_files_resource_observation_guest import operator_sample
from make_work_disk import make_image
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


FIXTURES = "tests/fixtures/file_semantics/"
WORKER = "/bin/files_capacity_worker.elf"
LAUNCHER = "/bin/files_capacity_launch.elf"
SEEDS = {"retained.bin": b"retained handle payload", "replacement.bin": b"replacement file",
         "victim.bin": b"truncate must preserve this"}
VOLUME_FIELDS = ("used", "limits", "closing", "pinned", "mounted", "recovery_failed")
MODES = ("clean", "exit", "launch")
SOURCE_NAMES = (
    *(FIXTURES + name for name in ("files_capacity_fixture.hpp", "files_capacity_worker.cpp", "files_capacity_launch.cpp")),
    "tests/f20_files_resource_observation_guest.py", "tests/boot_smoke.py", "tests/kernel_smoke.py",
    "tests/task_smoke.py", "tests/process_smoke.py", "tests/shell_launch_support.py", "scripts/seed_preflight.py",
    "scripts/toolchain.py", "config/toolchain.json", "scripts/make_work_disk.py", "scripts/work_disk.py",
    "scripts/work_disk_host.cpp", "scripts/run_qemu.py", Path(__file__).resolve().relative_to(ROOT).as_posix(),
)


def require(value, message):
    if not value:
        raise AssertionError(message)


def marker(guest, name, start):
    target = name.encode() + b" "
    guest.expect(target, start=start, timeout=30)
    guest.expect(b"\n", start=guest.output.index(target, start), timeout=5)
    rows = re.findall(re.escape(target) + rb"(\d+) (\d+)\r?$", bytes(guest.output[start:]), re.M)
    require(len(rows) == 1, f"expected one {name}, found {rows!r}")
    return tuple(map(int, rows[0]))


def launch(guest, program, args, *, with_create=False):
    verb = "spawn-command" if with_create else "spawn-file"
    output = command(guest, f"{verb} {program} {' '.join(args)}", b"started pid=", timeout=40)
    rows = re.findall(rb"\[loader\] started pid=(\d+)", output)
    require(len(rows) == 1, f"missing exact Xsh loader PID: {output[-2000:]!r}")
    return int(rows[0])


def wait(guest, pid):
    output = command(guest, f"wait {pid}", f"[wait] pid={pid} kind=".encode(), timeout=40)
    require(f"[wait] pid={pid} kind=exited code=0".encode() in output, f"unexpected exit: {output[-1800:]!r}")


def gate(guest, prefix, phase):
    command(guest, f"mkdir {prefix}{phase}", b"[files] directory created", timeout=20)


def volume_shape(sample):
    return {key: sample[key] for key in VOLUME_FIELDS}


def session_state(guest, baseline, held, pins):
    sessions, handles, descriptions, objects = baseline["used"]
    expected = dict(volume_shape(baseline), used=(sessions + 1, handles + held, descriptions + held, objects + 1),
                    pinned=baseline["pinned"] + pins)
    for _ in range(10):
        value = operator_sample(guest)
        if volume_shape(value) == expected:
            break
        pump(guest, 0.1)
    else:
        raise AssertionError(f"one Files session has wrong independent occupancy: {value!r} != {expected!r}")
    require(value["used"][2] < value["limits"][2] and value["used"][3] < value["limits"][3],
            "Files pressure must leave unrelated global tables with headroom")
    return value


def reclaimed(guest, baseline, baseline_resources):
    for _ in range(10):
        after = operator_sample(guest)
        guest_resources = resources(guest)
        if volume_shape(after) == volume_shape(baseline) and guest_resources == baseline_resources:
            return {"files": after, "resources": guest_resources}
        pump(guest, 0.1)
    raise AssertionError(f"Files or guest resource drift after complete wait: {after!r}, {guest_resources!r}")


def hold_case(guest, record, held, mode, prefix):
    baseline, baseline_resources = operator_sample(guest), resources(guest)
    record.update(mode=mode, status="failed", before=baseline, guest_resources_before=baseline_resources)
    start = len(guest.output)
    worker = launch(guest, WORKER, [mode, prefix])
    require(marker(guest, "F23_FILES_HELD", start) == (worker, held), "wrong actual Files session fill")
    record["saturated"] = session_state(guest, baseline, held, 1)
    if mode == "clean":
        command(guest, "mv /retained.bin /retained_old.bin", b"[files] renamed")
        command(guest, "mv /replacement.bin /retained.bin", b"[files] renamed")
    gate(guest, prefix, "d")
    require(marker(guest, "F23_FILES_DENIED", start) == (worker, held + 1), "wrong first denied open")
    record["denied_without_publication"] = session_state(guest, baseline, held, 1)
    record["first_refused_raw_open"] = held + 1

    peer = launch(guest, WORKER, ["peer", "renamed" if mode == "clean" else "original"])
    require(peer != worker and marker(guest, "F23_FILES_PEER", start) == (peer, len(SEEDS["victim.bin"])),
            "the independent Xsh-spawned session did not open or read the original victim contents")
    wait(guest, peer)
    record["independent_session"] = {"pid": peer, "verified_victim_bytes": len(SEEDS["victim.bin"]),
                                    "still_full": session_state(guest, baseline, held, 1)}

    gate(guest, prefix, "c")
    require(marker(guest, "F23_FILES_ONE_FREE", start) == (worker, held - 1), "missing single-slot release")
    record["one_slot_released"] = session_state(guest, baseline, held - 1, 1)
    gate(guest, prefix, "u")
    require(marker(guest, "F23_FILES_REUSED", start) == (worker, held), "missing fresh retained handle on reuse")
    record["refilled_with_retained_handle"] = session_state(guest, baseline, held, 1)
    gate(guest, prefix, "f")
    if mode == "clean":
        require(marker(guest, "F23_FILES_PIN_ONLY", start) == (worker, 1), "independently retained source did not stay live")
        record["only_retained_pin"] = session_state(guest, baseline, 1, 1)
        gate(guest, prefix, "z")
        require(marker(guest, "F23_FILES_CLOSED", start) == (worker, 0), "missing explicit last pin close")
    else:
        require(marker(guest, "F23_FILES_EXIT_HELD", start) == (worker, held), "worker did not exit while full")
    wait(guest, worker)
    record["reclaimed"] = reclaimed(guest, baseline, baseline_resources)
    if mode == "clean":
        command(guest, "mv /retained.bin /replacement.bin", b"[files] renamed")
        command(guest, "mv /retained_old.bin /retained.bin", b"[files] renamed")
    require(b"F23_FILES_FAIL" not in guest.output[start:], "Files worker reported failure")
    record["status"] = "passed"


def launch_case(guest, record, ceiling, prefix):
    baseline, baseline_resources = operator_sample(guest), resources(guest)
    record.update(mode="launch", status="failed", before=baseline, guest_resources_before=baseline_resources)
    start = len(guest.output)
    parent = launch(guest, LAUNCHER, [prefix], with_create=True)
    require(marker(guest, "F23_FILES_LAUNCH_HELD", start) == (255, 256), "expected full FD table and 256 Files handles")
    record["held"] = session_state(guest, baseline, 256, 0)
    gate(guest, prefix, "l")
    if ceiling == 256:
        require(marker(guest, "F23_FILES_LAUNCH_BLOCKED", start) == (parent, 256), "expected loader's Files refusal")
        record["launch_outcome"] = "files_limit_reached"
    else:
        pid, child = marker(guest, "F23_FILES_LAUNCH_DONE", start)
        require(pid == parent and child != parent and child > 0 and
                marker(guest, "F23_FILES_PEER", start) == (child, len(SEEDS["victim.bin"])),
                "actual native child did not access Files and exit successfully")
        record.update(launch_outcome="native_child_exited", child_pid=child)
    record["after_launch_while_held"] = session_state(guest, baseline, 256, 0)
    gate(guest, prefix, "z")
    wait(guest, parent)
    record["reclaimed"] = reclaimed(guest, baseline, baseline_resources)
    require(b"F23_FILES_FAIL" not in guest.output[start:], "native launcher probe reported failure")
    record["status"] = "passed"


def build_probes(system, directory, compiler):
    sdk = system / "sdk"
    results = []
    for executable, libc in ((WORKER, False), (LAUNCHER, True)):
        elf = directory / Path(executable).name
        source = ROOT / FIXTURES / (elf.stem + ".cpp")
        crt = sdk / ("crt0_posix.o" if libc else "crt0.o")
        archives = [str(sdk / "lib/libxos.a")]
        if libc:
            archives += [str(sdk / "lib/libxos_loader.a"), str(sdk / "lib/libc.a"), str(sdk / "lib/libm.a"), "-lgcc"]
        invocation = [compiler, *COMMON_FLAGS, *X86_FLAGS, "-isystem", str(sdk / "include"), str(source),
                      "-nostdlib", "-static", "-no-pie",
                      "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
                      "-T", str(sdk / "user.ld"), str(crt), "-Wl,--start-group", *archives, "-Wl,--end-group", "-o", str(elf)]
        with (directory / (elf.stem + "_compile.log")).open("w") as stream:
            subprocess.run(invocation, stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=60)
        results.append(elf)
    return results


def run_guest(system, output, binaries, policy, modes, report):
    ceiling = policy["file_handles_per_session"]
    limits = (policy["file_sessions"], policy["file_sessions"] * ceiling,
              policy["file_descriptions_system"], policy["file_objects_system"])
    with tempfile.TemporaryDirectory(prefix="xos_f23_files_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        for path, binary in zip((WORKER, LAUNCHER), binaries, strict=True):
            transfer(disk, "import", path, binary)
        inputs = report["inputs"]
        inputs["seeds"] = {}
        for name, data in SEEDS.items():
            seed = folder / name
            seed.write_bytes(data)
            transfer(disk, "import", "/" + name, seed)
            inputs["seeds"][name] = sha(seed)
        inputs["initial_work_disk_sha256"] = sha(disk)
        guest = Guest(system / "xos-install.iso", "f23_files_capacity", log_dir=output, work_disk=disk,
                      iso=True, qmp_enabled=False)
        try:
            qemu = guest.command[0]
            report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_sha256"] = sha(qemu)
            report["qemu_command"] = ["${QEMU}", *(value.replace(str(system), "${SYSTEM}")
                .replace(str(folder), "${GUEST_SCRATCH}").replace(str(output), "${OUTPUT}")
                for value in guest.command[1:])]
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            live = operator_sample(guest)
            require(live["limits"] == limits and live["mounted"] == 1 and live["recovery_failed"] == 0,
                    f"stock production Files limit or volume differs: {live!r}")
            report["initial_files_limits"] = live
            for index, mode in enumerate(modes):
                case = {}
                report["cases"].append(case)
                if mode == "launch":
                    launch_case(guest, case, ceiling, f"/v{index}")
                else:
                    hold_case(guest, case, ceiling, mode, f"/v{index}")
            command(guest, "sync", b"[files] sync=ok")
            require(sha(qemu) == report["qemu_sha256"] and all(sha(folder / name) == digest
                    for name, digest in inputs["seeds"].items()), "QEMU or original fixture bytes changed")
        finally:
            guest.close()
        verified = {}
        for name, data in SEEDS.items():
            target = folder / ("verified_" + name)
            transfer(disk, "export", "/" + name, target)
            require(target.read_bytes() == data, f"offline Files content differs: {name}")
            verified[name] = sha(target)
        report["offline_file_contents"] = verified


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT)
    parser.add_argument("--handles", type=int, choices=(256, 288), required=True, help="expected native Files session capacity")
    parser.add_argument("--objects", type=int, choices=(256, 512), default=256, help="expected global Files object capacity")
    parser.add_argument("--case", action="append", choices=MODES)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    modes = args.case or MODES
    require(len(set(modes)) == len(modes), "each selected case must be unique")
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(output != system and not output.is_relative_to(system) and not system.is_relative_to(output),
            "output overlaps the built system")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "scope": "ordinary native Files and Xsh with native newlib launch",
              "cases": [], "expected_fd_capacity": 256, "expected_files_handles": args.handles, "expected_files_objects": args.objects}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require(not manifest.get("files_uncertain_probe") and not manifest.get("vm1_probe"), "use a production-profile ISO")
        sdk = system / "sdk/manifest.json"
        policy = manifest["resource_capacity"]
        require(policy == json.loads(sdk.read_text())["resource_capacity"] and policy["descriptors"] == 256 and
                policy["file_handles_per_session"] == args.handles and policy["file_descriptions_system"] == 1024 and
                policy["file_objects_system"] == args.objects, "system and SDK must match the requested independent limits")
        hashes = {name: sha(ROOT / name) for name in SOURCE_NAMES}
        compiler = tool("g++")
        compiler_sha = sha(compiler)
        binaries = build_probes(system, output, compiler)
        elf_hashes = {binary.name: sha(binary) for binary in binaries}
        report["inputs"] = {"build_id": manifest["build_id"], "configuration": policy,
                            "system_manifest_sha256": sha(system / "manifest.json"), "sdk_manifest_sha256": sha(sdk),
                            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"], "fixtures": hashes,
                            "compiler_sha256": compiler_sha, "binaries": elf_hashes,
                            "compiler_version": subprocess.check_output([compiler, "--version"], text=True,
                                                                        timeout=10).splitlines()[0]}
        run_guest(system, output, binaries, policy, modes, report)
        require(bind_system(system, args.system_source.resolve()) == manifest and sha(compiler) == compiler_sha and
                all(sha(ROOT / name) == digest for name, digest in hashes.items()) and
                all(sha(binary) == elf_hashes[binary.name] for binary in binaries), "bound system, fixtures, or ELF changed")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as exc:
        report["error"] = str(exc)
        raise
    finally:
        write_report(output / "report.json", report)
    print(f"PASS F23 native FD256 / Files{args.handles} / objects{args.objects} session capacity")


if __name__ == "__main__":
    main()
