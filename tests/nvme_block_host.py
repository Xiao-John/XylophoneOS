# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile the production NVMe driver and adapter against a bounded device model."""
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
    parser.add_argument("--output", type=Path, default=ROOT / "build/nvme_block_host")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary = output / "nvme_block_host"
    checks = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
              if args.sanitize else ["-O2"])
    sources = ["tests/fixtures/ipc_device/nvme_block_host.cpp", "src/user/drivers/nvme_block.cpp",
               "src/user/services/block_backend.cpp", "src/user/services/fatfs_diskio.cpp"]
    command = [os.environ.get("CXX", "c++"), "-std=c++20", *checks, "-Wall", "-Wextra", "-Werror",
               "-DXOS_BLOCK_NVME_INSTANCE=49", "-I", str(ROOT / "src/third_party/fatfs"),
               "-I", str(ROOT / "src/user"), "-I", str(ROOT / "src/shared/include"),
               "-idirafter", str(ROOT / "src/user/include"),
               *(str(ROOT / source) for source in sources), "-o", str(binary)]
    subprocess.run(command, check=True)
    environment = os.environ.copy()
    if args.sanitize:
        environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
    results = []
    for arguments in ([], ["backend"]):
        run = subprocess.run([str(binary), *arguments], capture_output=True, text=True, env=environment)
        if run.returncode:
            raise SystemExit(run.stdout + run.stderr or f"fixture exited {run.returncode}")
        results.append(run)
    sources += ["src/user/drivers/nvme_block.hpp", "src/user/drivers/nvme_block_native.cpp",
                "src/user/drivers/block_observation.hpp", "src/user/services/block_backend.hpp",
                "tests/nvme_block_host.py"]
    report = {"status": "passed", "sanitizers": args.sanitize, "guest": "not_run_by_this_runner",
              "output": "".join(run.stdout for run in results), "stderr": "".join(run.stderr for run in results),
              "sources": {source: hashlib.sha256((ROOT / source).read_bytes()).hexdigest() for source in sources}}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(report["output"], end="")


if __name__ == "__main__":
    main()
