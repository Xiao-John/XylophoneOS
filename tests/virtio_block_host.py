# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production modern Virtio block driver with a host device model.

The fixture executes capability discovery, feature negotiation, DMA descriptor
construction, completion validation, FLUSH and reset failure paths. It does not
execute the kernel grant/PCI implementation or count as a QEMU guest pass.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apple-vz", action="store_true")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--output", type=Path, default=ROOT / "build/virtio_block_host")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary = output / "virtio_block_host"
    checks = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-omit-frame-pointer"]
              if args.sanitize else ["-O2"])
    sources = ["tests/fixtures/ipc_device/virtio_block_host.cpp", "src/user/drivers/virtio_block.cpp",
               "src/user/services/block_backend.cpp", "src/user/services/fatfs_diskio.cpp"]
    command = [os.environ.get("CXX", "c++"), "-std=c++20", *checks, "-Wall", "-Wextra", "-Werror",
               *(["-DXOS_VZ_BLOCK_RECHECKS=8"] if args.apple_vz else []),
               "-DXOS_BLOCK_VIRTIO_INSTANCE=49", "-I", str(ROOT / "src/third_party/fatfs"),
               "-I", str(ROOT / "src/user"), "-I", str(ROOT / "src/shared/include"),
               "-idirafter", str(ROOT / "src/user/include"),
               *(str(ROOT / source) for source in sources), "-o", str(binary)]
    subprocess.run(command, check=True)
    environment = os.environ.copy()
    if args.sanitize:
        # This fixture allocates no heap memory. LeakSanitizer is separate from
        # ASan/UBSan and cannot operate inside ptrace-based executor sandboxes.
        environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
    results = []
    for arguments in ([], ["readonly"], ["missing"], ["4k"], ["recover"]):
        run = subprocess.run([str(binary), *arguments], capture_output=True, text=True, env=environment, timeout=60)
        if run.returncode:
            raise SystemExit(run.stdout + run.stderr or f"fixture exited {run.returncode}")
        results.append(run)
    sources += ["src/user/drivers/virtio_block.hpp", "src/shared/include/xos/device_abi.hpp",
                "src/user/drivers/block_observation.hpp",
                "src/user/services/block_backend.hpp", "tests/virtio_block_host.py",
                "src/third_party/fatfs/ffconf.h", "src/shared/include/xos/resource_capacity.h"]
    report = {"status": "passed", "apple_vz": args.apple_vz, "sanitizers": args.sanitize, "guest": "not_run_by_this_runner",
              "output": "".join(run.stdout for run in results), "stderr": "".join(run.stderr for run in results),
              "sources": {source: hashlib.sha256((ROOT / source).read_bytes()).hexdigest() for source in sources}}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(report["output"], end="")


if __name__ == "__main__":
    main()
