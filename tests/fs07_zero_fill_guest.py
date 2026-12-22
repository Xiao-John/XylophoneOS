# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure and verify actual file growth on a fresh FAT32 work disk."""
import argparse
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tests")]
from boot_smoke import Guest
from dash_b2_smoke import build_probe
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, check_result, sha, write_report
from work_disk import transfer

PROBE = "tests/fixtures/file_semantics/zero_fill_guest.c"
SOURCES = (PROBE, "tests/fs07_zero_fill_guest.py")
MODES = ("ftruncate", "hole_write")


def samples_from(output):
    rows = re.findall(rb"^FS07_ZERO_FILL_SAMPLE (ftruncate|hole_write) ([0-6]) (\d+)\r?$",
                      output, re.MULTILINE)
    expected = [(mode, sample) for sample in range(7) for mode in MODES]
    if [(mode.decode(), int(sample)) for mode, sample, _ in rows] != expected:
        raise ValueError("missing, extra or out-of-order zero-fill samples")
    return {mode: [int(ns) for observed, _, ns in rows if observed.decode() == mode] for mode in MODES}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    if output.is_relative_to(system) or system.is_relative_to(output):
        parser.error("system and report directories must not overlap")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "scope": "guest syscall return latency on FAT32",
              "clock": "CLOCK_MONOTONIC", "zero_bytes_per_sample": 4 * 1024 * 1024 + 17,
              "inputs": {"sources": {name: sha(ROOT / name) for name in SOURCES}}}
    try:
        manifest = bind_system(system)
        probe = output / "zero_fill.elf"
        build_probe(ROOT / PROBE, probe, system / "sdk", extra_flags=("-Wall", "-Wextra", "-Werror"))
        report["inputs"].update(build_id=manifest["build_id"], system_manifest_sha256=sha(system / "manifest.json"),
                                sdk_manifest_sha256=sha(system / "sdk/manifest.json"), probe_sha256=sha(probe),
                                iso_sha256=manifest["artifacts"]["xos-install.iso"]["sha256"])
        report["storage_backend"] = manifest["storage_backend"]
        with TemporaryDirectory(prefix="fs07_zero_fill_", dir=output) as temporary:
            disk = Path(temporary) / "work.img"
            create_fat32(disk, 512)
            transfer(disk, "mkdir", "/bin")
            transfer(disk, "import", "/bin/zero_fill.elf", probe)
            guest = Guest(system / "xos-install.iso", "fs07_zero_fill", work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            try:
                qemu = guest.command[0]
                report["inputs"]["qemu_sha256"] = sha(qemu)
                report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
                boot_guest(guest)
                command(guest, "audio stop", b"audio: service stopped")
                baseline = resources(guest)
                transcript = command(guest, "exec-driver /bin/zero_fill.elf run", b"kind=exited code=", timeout=240)
                check_result(transcript, 0, (b"FS07_ZERO_FILL_PASS",))
                report["samples_ns"] = samples_from(transcript)
                report["median_ns"] = {mode: median(samples) for mode, samples in report["samples_ns"].items()}
                command(guest, "sync", b"[files] sync=ok")
                report["resources_before"], report["resources_after"] = baseline, resources(guest)
                if report["resources_before"] != report["resources_after"]:
                    raise AssertionError("file growth changed process resource baseline")
                if sha(qemu) != report["inputs"]["qemu_sha256"]:
                    raise ValueError("QEMU changed during the run")
            finally:
                guest.close()
                (output / "guest.serial.log").write_bytes(guest.output)
        if bind_system(system) != manifest or sha(probe) != report["inputs"]["probe_sha256"] or any(
                sha(ROOT / name) != digest for name, digest in report["inputs"]["sources"].items()):
            raise ValueError("bound inputs changed during the run")
        report["status"] = "passed"
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS FS-07 zero fill and guest timing", report["median_ns"])


if __name__ == "__main__":
    main()
