#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify one native threaded consumer, real file pin and immutable page supply."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f22_file_pager_guest import assert_reclaimed, receipt_from, require, sample, spawn, wait_for
from make_work_disk import make_image
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, sha, write_report
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer

PROGRAM = "/bin/threaded_pager.elf"
SOURCES = ("tests/fixtures/file_pager/threaded_pager_guest.cpp", "tests/fixtures/vm2/file_pager_fixture.hpp",
           "src/user/arch/x86_64/thread_core.cpp", "src/user/include/xos/thread_core.hpp",
           "tests/f22_threaded_pager_guest.py", "tests/f22_file_pager_guest.py")


def compile_probe(system, output):
    sdk = system / "sdk"
    include = output / "include/xos"
    include.mkdir(parents=True)
    shutil.copyfile(ROOT / SOURCES[3], include / "thread_core.hpp")
    compiler = tool("g++")
    binary = output / "threaded_pager.elf"
    objects = []
    with (output / "compile.log").open("w") as log:
        for name in (SOURCES[0], SOURCES[2]):
            source = ROOT / name
            obj = output / (source.stem + ".o")
            subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, "-ftls-model=local-exec",
                            "-I", str(include.parent), "-I", str(sdk / "include"),
                            "-c", str(source), "-o", str(obj)], check=True, stdout=log, stderr=subprocess.STDOUT)
            objects.append(obj)
        subprocess.run([compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
                        "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
                        "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"), *map(str, objects),
                        str(sdk / "lib/libxos.a"), "-o", str(binary)], check=True, stdout=log, stderr=subprocess.STDOUT)
    for obj in objects:
        obj.unlink()
    return binary


def run_guest(system, output, binary, report, cpus):
    with tempfile.TemporaryDirectory(prefix="xos_threaded_pager_guest_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        transfer(disk, "import", PROGRAM, binary)
        source = folder / "source.bin"
        source.write_bytes(bytes((((index * 37) ^ (index // 31)) + 9) & 255 for index in range(8192)))
        transfer(disk, "import", "/source.bin", source)
        report["inputs"]["source_sha256"] = sha(source)
        guest = Guest(system / "xos-install.iso", "f22_threaded_pager", work_disk=disk,
                      iso=True, log_dir=output, qmp_enabled=False, cpus=cpus)
        try:
            boot_guest(guest)
            online = re.search(rb"\[smp\] event=runtime online=(\d+)", guest.output)
            require(online is not None, "runtime online CPU count missing")
            report["online_cpus"] = int(online.group(1))
            require(report["online_cpus"] == cpus, "requested CPUs did not come online")
            command(guest, "audio stop", b"audio: service stopped")
            before = sample(guest)
            start = len(guest.output)
            provider = spawn(guest, PROGRAM, ["provider", "/source.bin"])
            owner, endpoint = receipt_from(guest, "F22_THREADED_READY", start)
            require(owner == provider and endpoint > 0, "provider identity")
            consumer = spawn(guest, PROGRAM, ["consumer", str(provider), str(endpoint)])
            for marker, value in (("LIMIT", 8), ("SHARED", 3), ("PRIVATE", 3), ("CLIENT_DONE", 0)):
                require(receipt_from(guest, "F22_THREADED_" + marker, start) == (consumer, value), marker)
            require(receipt_from(guest, "F22_THREADED_PROVIDER_DONE", start) == (provider, 6), "provider completion")
            wait_for(guest, consumer, "exited")
            wait_for(guest, provider, "exited")
            require(b"F22_PAGER_FAIL" not in guest.output[start:], "fixture assertion failed")
            report.update(before=before, after=assert_reclaimed(guest, before),
                          provider_pid=provider, consumer_pid=consumer,
                          actual_cpu_faults=6, supplied_pages=4, rejected_sibling_tokens=2,
                          consumer_thread_limit=8, worker_threads=3)
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=1)
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output), "output overlaps built system")
    output.mkdir(parents=True, exist_ok=False)
    profile = "BSP" if args.cpus == 1 else "SMP"
    report = {"status": "failed", "requested_cpus": args.cpus,
              "qualification": profile + " native mechanism, no libc/threaded-provider/fork qualification",
              "per_fault_cpu_observed": False}
    try:
        manifest = bind_system(system)
        require(not manifest.get("vm1_probe") and not manifest.get("cow1_probe"), "ordinary kernel required")
        source_ids = {name: sha(ROOT / name) for name in SOURCES}
        report["inputs"] = {"build_id": manifest["build_id"], "system_manifest_sha256": sha(system / "manifest.json"),
                            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"), "sources": source_ids}
        binary = compile_probe(system, output)
        report["inputs"]["fixture_sha256"] = sha(binary)
        run_guest(system, output, binary, report, args.cpus)
        require(bind_system(system) == manifest and all(sha(ROOT / name) == digest for name, digest in source_ids.items()),
                "input identity changed")
        report["status"] = "passed"
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 threaded pager native consumer")


if __name__ == "__main__":
    main()
