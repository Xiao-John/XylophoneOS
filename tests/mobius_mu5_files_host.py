#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run Notes on host Qt, the native Files client and real FatFs on a private memory disk."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from make_work_disk import make_image

SOURCE = ROOT / "tests/fixtures/mobius_picker"


def snapshot():
    paths = [Path(__file__), *SOURCE.glob("*"), ROOT / "scripts/make_work_disk.py",
             ROOT / "tests/fixtures/file_semantics/libc_service.cpp",
             ROOT / "tests/fixtures/file_semantics/file_semantics.cpp",
             ROOT / "src/user/ssg/pipe_wire.hpp", ROOT / "src/user/loader/elf.cpp",
             ROOT / "src/user/services/fatfs_unicode.cpp", ROOT / "src/user/services/files.cpp",
             ROOT / "src/user/drivers/block_observation.hpp", ROOT / "src/user/services/block_backend.hpp",
             ROOT / "src/user/services/files_read_sweep.hpp", ROOT / "src/user/services/files_resource_observation.hpp",
             ROOT / "src/user/sdk/file_client.cpp", ROOT / "src/user/sdk/text.cpp",
             ROOT / "src/ports/qt6/aurora/assets/aurora.bmp"]
    for folder in ("src/user/include/xos", "src/shared/include/xos", "src/ports/qt6/editor",
                   "src/ports/qt6/aurora", "src/third_party/fatfs"):
        paths.extend(path for path in (ROOT / folder).iterdir() if path.suffix in (".h", ".c", ".cpp", ".hpp"))
    return {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted(set(paths)) if path.is_file()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--session-appearance", action="store_true",
                        help="change the application color scheme while the picker loses focus")
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    if args.jobs <= 0:
        parser.error("Use a positive job count")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "sources": snapshot(), "sanitize": args.sanitize,
              "scope": "offscreen host Widgets, Files, SDK and FatFs, simulated kernel IPC",
              "guest": "not_run_by_host_test"}
    try:
        subprocess.run(["cmake", "-S", SOURCE, "-B", out, "-G", "Ninja",
                        "-DPICKER_SESSION_APPEARANCE=" + ("ON" if args.session_appearance else "OFF"),
                        "-DPICKER_SANITIZE=" + ("ON" if args.sanitize else "OFF")], check=True)
        subprocess.run(["cmake", "--build", out, "--parallel", str(args.jobs)], check=True)
        with TemporaryDirectory(dir=out) as tmp:
            image = Path(tmp) / "private.img"
            image.write_bytes(make_image())
            command = [out / "picker_host", image, "--windowed"]
            completed = subprocess.run(command, cwd=out, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                       env={**os.environ, "QT_QPA_PLATFORM": "offscreen",
                                            "ASAN_OPTIONS": "detect_leaks=0"}, timeout=180)
            (out / "host.log").write_text(completed.stdout)
            print(completed.stdout, end="")
            completed.check_returncode()
            report["checks"] = [line for line in completed.stdout.splitlines() if line.startswith("PASS ")]
            if args.session_appearance:
                report["appearance"] = [line for line in completed.stdout.splitlines()
                                        if line.startswith("EDITOR_APPEARANCE ")]
                if report["appearance"] != ["EDITOR_APPEARANCE scheme=1 modified=0",
                                            "EDITOR_APPEARANCE scheme=0 modified=1",
                                            "EDITOR_APPEARANCE scheme=1 modified=1"]:
                    raise RuntimeError("appearance change or dirty state mismatch")
            if len(report["checks"]) != 14 or not report["checks"][-1].startswith("PASS Notes picker Qt "):
                raise RuntimeError("incomplete picker host checks")
        if snapshot() != report["sources"]:
            raise RuntimeError("source changed during qualification")
        report["status"] = "passed"
    finally:
        (out / "report.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
