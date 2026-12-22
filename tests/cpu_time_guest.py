#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check native CPU accounting in the ordinary single-vCPU XOS guest."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from boot_smoke import Guest
from dash_b2_smoke import build_probe
from make_work_disk import create_fat32
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, run_case, sha, write_report
from work_disk import transfer

ROOT = Path(__file__).resolve().parents[1]
PROBE = Path("tests/fixtures/cpu_time_probe.cpp")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    if output.is_relative_to(system) or system.is_relative_to(output):
        parser.error("system and report directories must not overlap")
    output.mkdir(parents=True, exist_ok=False)
    sources = {name: sha(ROOT / name) for name in (str(PROBE), "tests/cpu_time_guest.py")}
    report = {"status": "failed", "scope": "ordinary native guest, single vCPU, TCG",
              "inputs": {"sources": sources}, "checks": []}
    try:
        manifest = bind_system(system)
        compiler = shutil.which("x86_64-elf-gcc")
        if compiler is None:
            raise FileNotFoundError("x86_64-elf-gcc")
        report["inputs"].update(build_id=manifest["build_id"], sdk_manifest_sha256=sha(system / "sdk/manifest.json"),
                                system_manifest_sha256=sha(system / "manifest.json"), compiler_sha256=sha(compiler),
                                iso_sha256=manifest["artifacts"]["xos-install.iso"]["sha256"])
        probe = output / "cpu_time.elf"
        build_probe(ROOT / PROBE, probe, system / "sdk",
                    extra_flags=("-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror"))
        report["inputs"]["probe_sha256"] = sha(probe)
        with tempfile.TemporaryDirectory(prefix="bt06_cpu_time_", dir=output) as temporary:
            disk = Path(temporary) / "work.img"
            create_fat32(disk, 512)
            transfer(disk, "mkdir", "/bin")
            transfer(disk, "import", "/bin/cpu_time.elf", probe)
            guest = Guest(system / "xos-install.iso", "cpu_time", work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            try:
                qemu = guest.command[0]
                report["inputs"]["qemu_sha256"] = sha(qemu)
                report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
                boot_guest(guest)
                command(guest, "audio stop", b"audio: service stopped")
                for attempt in range(1, 3):
                    run_case(guest, report, f"cpu_time_{attempt}", "xsh", "exec-driver /bin/cpu_time.elf",
                             (b"[cpu-time] process_thread_sleep_wait_times_clock=PASS",), timeout=180)
                if sha(qemu) != report["inputs"]["qemu_sha256"]:
                    raise ValueError("QEMU changed during qualification")
            finally:
                guest.close()
        if bind_system(system) != manifest or sha(compiler) != report["inputs"]["compiler_sha256"] or any(
                sha(ROOT / name) != digest for name, digest in sources.items()):
            raise ValueError("bound inputs changed during qualification")
        if sha(probe) != report["inputs"]["probe_sha256"]:
            raise ValueError("probe changed during qualification")
        report["status"] = "passed"
    finally:
        write_report(output / "report.json", report)
    print("PASS BT-06 single-vCPU CPU accounting, wait attribution and native libc time bridges")


if __name__ == "__main__":
    main()
