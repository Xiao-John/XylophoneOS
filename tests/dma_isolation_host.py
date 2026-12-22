# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production VT-d table/register code and device-grant release ordering."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--output", type=Path, default=ROOT / "build/dma_isolation_host")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary = output / "dma_isolation_host"
    checks = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
              if args.sanitize else ["-O2"])
    source = "tests/fixtures/ipc_device/dma_isolation_host.cpp"
    command = [os.environ.get("CXX", "c++"), "-std=c++20", *checks, "-Wall", "-Wextra", "-Werror",
               "-I", str(ROOT / "src/kernel"), "-I", str(ROOT / "src/kernel/include"),
               "-I", str(ROOT / "src/shared/include"), str(ROOT / source), "-o", str(binary)]
    subprocess.run(command, check=True)
    environment = os.environ.copy()
    if args.sanitize:
        environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
    run = subprocess.run([str(binary)], capture_output=True, text=True, env=environment)
    if run.returncode:
        raise SystemExit(run.stdout + run.stderr or f"fixture exited {run.returncode}")
    sources = [source, "src/kernel/platform/pc/vtd_remapping.hpp", "src/kernel/core/device_grants.hpp",
               "src/kernel/include/xos/device_backend.hpp", "tests/dma_isolation_host.py"]
    report = {"status": "passed", "sanitizers": args.sanitize, "guest": "not_run_by_this_runner",
              "output": run.stdout, "stderr": run.stderr,
              "sources": {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in sources}}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(report["output"], end="")


if __name__ == "__main__":
    main()
