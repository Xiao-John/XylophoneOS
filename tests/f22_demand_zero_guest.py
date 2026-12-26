#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise anonymous demand-zero through an ordinary kernel and native SDK."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from make_work_disk import make_image
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, check_result, sha, write_report
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


SOURCE = ROOT / "tests/fixtures/vm2/demand_zero_probe.cpp"
PROGRAM = "/bin/demand_zero.elf"
BASE = 0x100000000000
CASES = (
    ("basic", "exec-file", False, (
        "F22_DEMAND_CPU_OK", "F22_DEMAND_COPYIN_OK", "F22_DEMAND_COPYOUT_OK",
        "F22_DEMAND_BAD_TAIL_OK", "F22_DEMAND_LIFECYCLE_OK",
    )),
    ("budget", "exec-driver", False, ("F22_DEMAND_BUDGET_ROLLBACK_OK",)),
    ("wait_word", "exec-file", False, ("F22_DEMAND_WAIT_WORD_OK",)),
    ("fork", "exec-driver", False, ("F22_DEMAND_FORK_OK",)),
    ("fault_read_only", "exec-file", True, ("F22_DEMAND_FAULT_READ_ONLY",)),
    ("fault_nx", "exec-file", True, ("F22_DEMAND_FAULT_NX",)),
    ("fault_decommit", "exec-file", True, ("F22_DEMAND_FAULT_DECOMMIT",)),
)


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def compile_probe(system, output):
    sdk = system / "sdk"
    compiler = tool("g++")
    obj, elf = output / "probe.o", output / "probe.elf"
    # The mechanism-only thread helpers are bound source headers for this
    # probe; the ordinary SDK supplies its ABI, startup and runtime.
    commands = (
        [compiler, *COMMON_FLAGS, *X86_FLAGS, "-I", str(sdk / "include"),
         "-idirafter", str(ROOT / "src/user/include"), "-c", str(SOURCE), "-o", str(obj)],
        [compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
         "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
         "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"), str(obj), str(sdk / "lib/libxos.a"), "-o", str(elf)],
    )
    with (output / "compile.log").open("w") as log:
        for arguments in commands:
            subprocess.run(arguments, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    return elf


def run_case(guest, case, receipt):
    mode, entrance, fault, markers = case
    receipt.update(mode=mode, entrance=entrance, status="failed")
    before = resources(guest)
    receipt["resources_before"] = before
    output = command(guest, f"{entrance} {PROGRAM} {mode}", b"xsh> ", timeout=90)
    require(b"F22_DEMAND_FAIL" not in output, f"{mode}: {output[-3500:]!r}")
    encoded = tuple(marker.encode() for marker in markers)
    if fault:
        match = re.search(rb"\[loader\] started pid=(\d+)", output)
        require(match is not None, f"{mode}: guest did not start the probe: {output[-3500:]!r}")
        wait = re.search(rb"\[wait\] pid=(\d+) kind=faulted code=-?\d+ vector=14 address=(\d+)", output)
        require(wait is not None and wait[1] == match[1] and int(wait[2]) == BASE
                and all(marker in output.splitlines() for marker in encoded),
                f"{mode}: wrong fault or missing marker: {output[-3500:]!r}")
        receipt.update(vector=14, address=BASE)
    else:
        receipt["exit_code"] = check_result(output, 0, encoded)
    after = resources(guest)
    receipt["resources_after"] = after
    require(after == before, f"{mode} did not restore physical pages, tasks and completions")
    receipt.update(status="passed", markers=list(markers))


def run_guest(system, output, elf, report):
    with tempfile.TemporaryDirectory(prefix="xos_demand_zero_") as temporary:
        disk = Path(temporary) / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        transfer(disk, "import", PROGRAM, elf)
        guest = Guest(system / "xos-install.iso", "f22_demand_zero", work_disk=disk, iso=True,
                      log_dir=output, qmp_enabled=False)
        try:
            version = subprocess.check_output([guest.command[0], "--version"], text=True, timeout=10)
            report["qemu_version"] = version.splitlines()[0]
            report["qemu_command"] = [
                argument.replace(str(system), "${SYSTEM}").replace(str(disk), "${WORK_DISK}")
                for argument in ["${QEMU}", *guest.command[1:]]
            ]
            boot_guest(guest)
            for case in CASES:
                receipt = {}
                report["checks"].append(receipt)
                run_case(guest, case, receipt)
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output),
            "output cannot contain or replace the system directory")
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), "use a fresh output directory")
    report = {"status": "failed", "checks": []}
    try:
        manifest = bind_system(system)
        require(not manifest.get("vm1_probe"), "demand-zero gate requires the ordinary kernel")
        fixture_hash = sha(SOURCE)
        report["binding"] = {
            "build_id": manifest["build_id"],
            "system_manifest_sha256": sha(system / "manifest.json"),
            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"),
            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"],
            "probe_source_sha256": fixture_hash,
            "runner_sha256": sha(Path(__file__).resolve()),
        }
        elf = compile_probe(system, output)
        report["binding"]["probe_sha256"] = sha(elf)
        run_guest(system, output, elf, report)
        require(bind_system(system) == manifest and sha(SOURCE) == fixture_hash,
                "system or probe source changed during the run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 demand-zero guest and resource recovery")


if __name__ == "__main__":
    main()
