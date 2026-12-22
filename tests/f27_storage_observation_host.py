# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production Files op35, SDK validation and geometry-aware block_bench."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from host_tools import gc_sections_flags

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from make_work_disk import make_image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--output", type=Path, default=ROOT / "build/f27_storage_observation")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    flags = [os.environ.get("CXX", "c++"), "-std=c++20", "-O1", "-g",
             "-ffunction-sections", "-fdata-sections", "-DXOS_BLOCK_VIRTIO_INSTANCE=49",
             "-I", str(ROOT / "src/shared/include"), "-I", str(ROOT / "src/third_party/fatfs"),
             "-I", str(ROOT / "src/user"), "-idirafter", str(ROOT / "src/user/include")]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    sources = ["src/third_party/fatfs/ff.c", "src/user/services/fatfs_unicode.cpp",
               "src/user/loader/elf.cpp", "src/user/sdk/file_client.cpp"]
    objects = []
    for path in sources:
        source = ROOT / path
        obj = output / f"{source.stem}.o"
        extra = ["-x", "c++", "-w"] if source.suffix == ".c" else []
        subprocess.run([*flags, *extra, "-c", str(source), "-o", str(obj)], check=True)
        objects.append(str(obj))
    fixture = "tests/fixtures/file_semantics/storage_observation_host.cpp"
    binary = output / "storage_observation_host"
    subprocess.run([*flags, str(ROOT / fixture), *objects, *gc_sections_flags(), "-o", str(binary)], check=True)
    environment = os.environ.copy()
    if args.sanitize:
        environment["ASAN_OPTIONS"] = environment.get("ASAN_OPTIONS", "") + ":detect_leaks=0"
    disk = output / 'recovery_fixture.img'
    disk.write_bytes(make_image())
    run = subprocess.run([str(binary), str(disk)], capture_output=True, text=True, env=environment)
    sources += [fixture, "tests/fixtures/file_semantics/file_semantics.cpp", "src/user/services/files.cpp",
                "src/user/services/block_backend.hpp", "src/user/drivers/block_observation.hpp",
                "src/shared/include/xos/file_abi.hpp", "src/user/include/xos/file_client.hpp",
                "tests/f27_storage_observation_host.py"]
    report = {"status": "passed" if not run.returncode else "failed", "sanitizers": args.sanitize,
              "scope": "production Files dispatcher and SDK with instrumented block provider",
              "guest": "not_run_by_this_runner", "output": run.stdout, "stderr": run.stderr,
              "sources": {path: hashlib.sha256((ROOT / path).read_bytes()).hexdigest() for path in sources}}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(run.stdout, end="")
    if run.returncode:
        raise SystemExit(run.stderr or f"fixture exited {run.returncode}")


if __name__ == "__main__":
    main()
