# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compare warm relative stat calls at two path depths on one native FAT32 guest."""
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

PROBE = "tests/fixtures/file_semantics/relative_stat_guest.c"
SOURCES = (PROBE, "tests/fs05_relative_stat_guest.py")
DEPTHS = (1, 12)
BATCHES = 7
CALLS_PER_BATCH = 512


def samples_from(transcript):
    rows = [tuple(map(int, match)) for match in re.findall(
        rb"^FS05_RELATIVE_STAT_SAMPLE (\d+) (\d+) (\d+) (\d+)\r?$", transcript, re.MULTILINE)]
    expected = [(DEPTHS[(batch + position) % len(DEPTHS)], batch, CALLS_PER_BATCH)
                for batch in range(BATCHES) for position in range(len(DEPTHS))]
    if [row[:3] for row in rows] != expected:
        raise ValueError("missing, unexpected or out-of-order relative stat samples")
    return {str(depth): [ns for observed, _, _, ns in rows if observed == depth] for depth in DEPTHS}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    if output.is_relative_to(system) or system.is_relative_to(output):
        parser.error("system and report directories must not overlap")
    output.mkdir(parents=True, exist_ok=False)
    sources = {name: sha(ROOT / name) for name in SOURCES}
    report = {"status": "failed", "scope": "current native libc, warm relative stat on FAT32",
              "clock": "CLOCK_MONOTONIC", "directory_depths": DEPTHS,
              "calls_per_batch": CALLS_PER_BATCH, "inputs": {"sources": sources}}
    try:
        manifest = bind_system(system)
        probe = output / "relative_stat.elf"
        build_probe(ROOT / PROBE, probe, system / "sdk", extra_flags=("-Wall", "-Wextra", "-Werror"))
        report["inputs"].update(build_id=manifest["build_id"], system_manifest_sha256=sha(system / "manifest.json"),
                                sdk_manifest_sha256=sha(system / "sdk/manifest.json"), probe_sha256=sha(probe),
                                iso_sha256=manifest["artifacts"]["xos-install.iso"]["sha256"])
        report["storage_backend"] = manifest["storage_backend"]
        with TemporaryDirectory(prefix="fs05_relative_stat_", dir=output) as temporary:
            disk = Path(temporary) / "work.img"
            create_fat32(disk, 512)
            transfer(disk, "mkdir", "/bin")
            transfer(disk, "import", "/bin/relative_stat.elf", probe)
            guest = Guest(system / "xos-install.iso", "fs05_relative_stat", work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            try:
                qemu = guest.command[0]
                report["inputs"]["qemu_sha256"] = sha(qemu)
                report["qemu_version"] = subprocess.check_output([qemu, "--version"], text=True, timeout=10).splitlines()[0]
                boot_guest(guest)
                command(guest, "audio stop", b"audio: service stopped")
                report["resources_before"] = resources(guest)
                transcript = command(guest, "exec-driver /bin/relative_stat.elf run", b"kind=exited code=", timeout=240)
                check_result(transcript, 0, (b"FS05_RELATIVE_STAT_PASS",))
                report["samples_ns"] = samples_from(transcript)
                report["median_ns_per_call"] = {depth: median(samples) / CALLS_PER_BATCH
                                                for depth, samples in report["samples_ns"].items()}
                if not all(report["median_ns_per_call"].values()):
                    raise ValueError("a median batch had no elapsed clock ticks")
                command(guest, "sync", b"[files] sync=ok")
                report["resources_after"] = resources(guest)
                if report["resources_before"] != report["resources_after"]:
                    raise AssertionError("relative stat changed process resource baseline")
                if sha(qemu) != report["inputs"]["qemu_sha256"]:
                    raise ValueError("QEMU changed during the run")
            finally:
                guest.close()
                (output / "guest.serial.log").write_bytes(guest.output)
        if bind_system(system) != manifest or sha(probe) != report["inputs"]["probe_sha256"] or any(
                sha(ROOT / name) != digest for name, digest in sources.items()):
            raise ValueError("bound inputs changed during the run")
        report["status"] = "passed"
    except Exception as error:
        report["error_kind"] = type(error).__name__
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS FS-05 relative stat depth and guest timing", report["median_ns_per_call"])


if __name__ == "__main__":
    main()
