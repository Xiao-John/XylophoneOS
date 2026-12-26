# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the production F26 snapshot core against sparse volatile/durable blocks."""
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
    parser.add_argument("--output", type=Path, default=ROOT / "build/application_volume_host")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary = output / "application_volume_host"
    flags = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
              "-fno-sanitize-recover=all"] if args.sanitize else ["-O2"])
    sources = ["tests/fixtures/application_volume_host.cpp", "src/user/storage/application_volume.cpp"]
    command = [os.environ.get("CXX", "c++"), "-std=c++20", *flags, "-Wall", "-Wextra", "-Werror",
               "-I", str(ROOT / "src/user"), "-I", str(ROOT / "src/shared/include"),
               "-idirafter", str(ROOT / "src/user/include"),
               *(str(ROOT / source) for source in sources), "-o", str(binary)]
    subprocess.run(command, check=True)
    environment = os.environ.copy()
    if args.sanitize:
        # LeakSanitizer cannot operate in ptrace-based executor sandboxes.
        environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
    run = subprocess.run([str(binary)], capture_output=True, text=True, env=environment)
    sources += ["src/user/storage/application_volume.hpp", "src/user/include/xos/fault_sha256.hpp",
                "tests/application_volume_host.py"]
    report = {
        "status": "passed" if run.returncode == 0 else "failed",
        "sanitizers": args.sanitize,
        "scope": "production snapshot core with sparse volatile/durable host block device",
        "guest": "not_run_by_this_runner",
        "output": run.stdout,
        "stderr": run.stderr,
        "sources": {source: hashlib.sha256((ROOT / source).read_bytes()).hexdigest() for source in sources},
    }
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(run.stdout, end="")
    if run.returncode:
        raise SystemExit(run.stderr or f"fixture exited {run.returncode}")


if __name__ == "__main__":
    main()
