#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify pager headroom through real native RPCs and CPU page faults."""

import argparse
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f22_file_pager_guest import assert_reclaimed, create_gate, receipt_from, require, sample, spawn, wait_for
from make_work_disk import create_fat32
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer

PROBE = "/bin/f23_pager_capacity.elf"
FIXTURE = "tests/fixtures/ipc_v1/f23_pager_capacity.cpp"
CORE = "src/user/arch/x86_64/thread_core.cpp"
SOURCES = (
    FIXTURE, CORE, "src/user/include/xos/thread_core.hpp", "tests/fixtures/vm2/file_pager_fixture.hpp",
    "tests/fixtures/vm2/shared_pager_fixture.hpp", "tests/f23_ipc_pager_capacity_guest.py",
    "tests/f22_file_pager_guest.py", "tests/f20_ipc_resource_guest.py",
    "tests/f20_files_resource_observation_guest.py", "tests/shell_launch_support.py",
    "tests/boot_smoke.py", "tests/process_smoke.py", "tests/task_smoke.py",
    "scripts/toolchain.py", "scripts/make_work_disk.py", "scripts/work_disk.py",
)
PAGE = 4096
MAX_CALLS = 32
PREFIX = "/f23"


def build_probe(system, output):
    sdk = system / "sdk"
    compiler = tool("g++")
    out = output / "f23_pager_capacity.elf"
    objects = []
    with (output / "compile.log").open("w") as log:
        for source in (FIXTURE, CORE):
            path = output / (Path(source).stem + ".o")
            subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, "-I", sdk / "include", "-I",
                            ROOT / "src/user/include", "-c", ROOT / source, "-o", path],
                           check=True, stdout=log, stderr=subprocess.STDOUT, timeout=45)
            objects.append(path)
        subprocess.run([compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
                        "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
                        "-T", sdk / "user.ld", sdk / "crt0.o", *objects, sdk / "lib/libxos.a", "-o", out],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=45)
    for path in objects:
        path.unlink()
    return out, sha(compiler)


def occupancy(guest, calls, queued, delivered):
    for _ in range(12):
        observed = sample(guest)
        if observed["ipc"][-2:] == [calls, MAX_CALLS] and observed["ipc_details"][:2] == [queued, delivered]:
            return observed
        pump(guest, 0.1)
    raise AssertionError(f"expected pending/queued/delivered {(calls, queued, delivered)}, got {observed!r}")


def probe(guest, allowed, observations):
    start = len(guest.output)
    pid = spawn(guest, PROBE, ("probe", "admitted" if allowed else "denied"))
    wanted = (pid, int(allowed))
    require(receipt_from(guest, "F23_PROBE_STARTED", start) == wanted, "independent RPC probe did not start")
    if allowed:
        observations["returned_credit"] = occupancy(guest, 32, 32, 0)
    require(receipt_from(guest, "F23_PROBE_FINISHED", start) == wanted, "wrong ordinary RPC result")
    wait_for(guest, pid, "exited")
    return pid


def run(guest, report, source):
    boot_guest(guest)
    command(guest, "audio stop", b"xsh> ")
    baseline = sample(guest)
    require(baseline["ipc"][-2:] == [0, MAX_CALLS] and baseline["ipc_details"][:2] == [0, 0],
            "ordinary guest has unexpected pending IPC")
    report["baseline"] = baseline
    marks = report["observations"] = {}
    start = len(guest.output)
    rpc = spawn(guest, PROBE, ("rpc", PREFIX))
    require(receipt_from(guest, "F23_RPC_WORKERS", start) == (rpc, MAX_CALLS), "ordinary workers did not start")
    marks["ordinary_only_full"] = occupancy(guest, 32, 32, 0)
    rejected_without_mapping = probe(guest, False, marks)
    require(rejected_without_mapping != rpc, "probe is not an independent process")

    provider = spawn(guest, PROBE, ("provider", source, PREFIX))
    require(receipt_from(guest, "F23_PROVIDER_READY", start) == (provider, 2), "pager provider not ready")
    client = spawn(guest, PROBE, ("consumer", str(provider), PREFIX))
    require(len({rpc, provider, client}) == 3, "distinct ordinary and pager trees")
    report["processes"] = {"ordinary": rpc, "provider": provider, "client": client}
    require(receipt_from(guest, "F23_MAP_DENIED", start) == (client, 0), "full-pool pager binding was not rejected")
    marks["map_denied_at_full_pool"] = occupancy(guest, 32, 32, 0)
    create_gate(guest, PREFIX + "a")
    require(receipt_from(guest, "F23_RPC_RELEASED_ONE", start) == (rpc, 1), "no ordinary record released")
    marks["one_ordinary_call_replied"] = occupancy(guest, 31, 31, 0)

    create_gate(guest, PREFIX + "m")
    require(receipt_from(guest, "F23_TWO_MAPPED", start) == (client, 2), "cannot map both ranges with one slot")
    marks["two_ranges_one_credit"] = occupancy(guest, 31, 31, 0)
    require(marks["two_ranges_one_credit"]["files"]["pinned"] == baseline["files"]["pinned"] + 1,
            "provider has no retained Files content")
    probe(guest, False, marks)

    create_gate(guest, PREFIX + "g")
    require(receipt_from(guest, "F23_READ_PENDING", start) == (provider, 0), "missing delivered CPU read fault")
    marks["cold_read_pending"] = occupancy(guest, 32, 31, 1)
    create_gate(guest, PREFIX + "r")
    require(receipt_from(guest, "F23_READ_DONE", start) == (client, 234), "wrong supplied read byte")
    marks["cold_read_done"] = occupancy(guest, 31, 31, 0)

    create_gate(guest, PREFIX + "w")
    require(receipt_from(guest, "F23_WRITE_PENDING", start) == (provider, 0), "missing delivered CPU write fault")
    marks["cold_private_write_pending"] = occupancy(guest, 32, 31, 1)
    create_gate(guest, PREFIX + "s")
    require(receipt_from(guest, "F23_WRITE_DONE", start) == (client, 172), "private COW store failed")
    marks["cold_private_write_done"] = occupancy(guest, 31, 31, 0)

    create_gate(guest, PREFIX + "u")
    require(receipt_from(guest, "F23_ONE_UNMAPPED", start) == (client, 1), "first map did not retire")
    probe(guest, False, marks)
    create_gate(guest, PREFIX + "v")
    require(receipt_from(guest, "F23_BOTH_UNMAPPED", start) == (client, 0), "last map did not retire")
    wait_for(guest, client, "exited")
    probe(guest, True, marks)
    marks["probe_expired"] = occupancy(guest, 31, 31, 0)

    create_gate(guest, PREFIX + "d")
    require(receipt_from(guest, "F23_RPC_DRAINED", start) == (rpc, 32), "ordinary replies did not all complete")
    wait_for(guest, rpc, "exited")
    create_gate(guest, PREFIX + "z")
    require(receipt_from(guest, "F23_PROVIDER_DONE", start) == (provider, 0), "original Files bytes or cleanup failed")
    wait_for(guest, provider, "exited")
    require(b"F22_PAGER_FAIL" not in guest.output[start:], "guest fixture reported a failure")
    report["reclaimed"] = assert_reclaimed(guest, baseline)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--system-source", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(not output.is_relative_to(system) and not system.is_relative_to(output), "output overlaps system")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "scope": "ordinary native sys88 RPC and independent Files pager/COW",
              "inputs": {"sources": {name: sha(ROOT / name) for name in SOURCES}}}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require(not manifest.get("vm1_probe"), "ordinary native system required")
        probe_image, compiler = build_probe(system, output)
        report["inputs"].update(build_id=manifest["build_id"], system_manifest=sha(system / "manifest.json"),
                                sdk_manifest=sha(system / "sdk/manifest.json"),
                                iso=manifest["artifacts"]["xos-install.iso"]["sha256"],
                                fixture_elf=sha(probe_image), compiler=compiler)
        with TemporaryDirectory(prefix="f23_pager_capacity_", dir=output) as directory:
            disk = Path(directory) / "work.img"
            source = Path(directory) / "pager_source"
            source.write_bytes(bytes((((index * 37) ^ (index // 31)) + 9) & 255 for index in range(PAGE)))
            report["inputs"]["file_sha256"] = sha(source)
            create_fat32(disk, 512)
            transfer(disk, "mkdir", "/bin")
            transfer(disk, "import", PROBE, probe_image)
            transfer(disk, "import", "/pager_source", source)
            guest = Guest(system / "xos-install.iso", "f23_ipc_pager", work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            try:
                qemu = guest.command[0]
                report["inputs"]["qemu_sha256"] = sha(qemu)
                report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True,
                                                                 timeout=10).splitlines()[0]
                run(guest, report, "/pager_source")
                require(sha(qemu) == report["inputs"]["qemu_sha256"] and
                        sha(source) == report["inputs"]["file_sha256"], "guest inputs changed")
            finally:
                guest.close()
                (output / "guest.serial.log").write_bytes(guest.output)
        require(bind_system(system, args.system_source.resolve()) == manifest and
                all(sha(ROOT / name) == value for name, value in report["inputs"]["sources"].items()) and
                sha(probe_image) == report["inputs"]["fixture_elf"], "bound inputs changed")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F23 ordinary IPC saturation, pager fault progress and full reclamation")


if __name__ == "__main__":
    main()
