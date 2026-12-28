#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Notes-style staged saves through the native SDK, glibc and real Files/FatFs."""
from pathlib import Path
import argparse
import subprocess
import sys
import tempfile

from host_tools import IS_DARWIN, gc_sections_flags, host_cc, host_compiler

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from make_work_disk import make_image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    overlay = ROOT / "src/ports/glibc/sysdeps/xos"
    flags = ["-O1", "-ffunction-sections", "-fdata-sections", "-D_GNU_SOURCE",
             "-iquote", str(overlay), "-I", str(ROOT / "src/shared/include"),
             "-I", str(ROOT / "src/third_party/fatfs"), "-idirafter", str(ROOT / "src/user/include")]
    if args.sanitize:
        flags.extend(["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                      "-fno-omit-frame-pointer"])
    # Use host libc declarations while compiling the production C runtime.
    darwin_stat = [f"-Dst_{field}tim=st_{field}timespec" for field in "amc"] if IS_DARWIN else []
    with tempfile.TemporaryDirectory(prefix="xos_replace_receipts_") as temp:
        output = Path(temp)
        objects = []
        for name in ("xos_file_session", "xos_file_runtime", "xos_net2_socket"):
            obj = output / f"{name}.o"
            subprocess.run([host_cc(), "-std=c11", *flags, *darwin_stat,
                            "-DXOS_GLIBC_FILE_TEST", "-c", overlay / f"{name}.c", "-o", obj], check=True)
            objects.append(obj)
        sources = ["tests/fixtures/glibc_g3/replace_receipts.cpp",
                   "tests/fixtures/file_semantics/libc_service.cpp",
                   "src/user/sdk/file_client.cpp", "src/user/sdk/text.cpp",
                   "src/user/services/fatfs_unicode.cpp", "src/user/loader/elf.cpp",
                   "src/third_party/fatfs/ff.c"]
        binary = output / "replace_receipts"
        subprocess.run([host_compiler(), "-std=c++20", *flags, *objects, "-x", "c++",
                        *(ROOT / name for name in sources), *gc_sections_flags(), "-o", binary], check=True)
        image = output / "private.img"
        image.write_bytes(make_image())
        subprocess.run([binary, image], check=True, timeout=60)


if __name__ == "__main__":
    main()
