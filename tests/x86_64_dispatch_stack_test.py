# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production x86-64 dispatch-stack policy with synthetic frames."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

root = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    arch = root / "src/kernel/arch/x86_64"
    source = (arch / "exceptions.cpp").read_text()
    implementation = definition(source, 'extern "C" xos::u64 interrupt_dispatch_stack(')
    with tempfile.TemporaryDirectory(prefix="xos_stack_") as folder:
        temp = Path(folder)
        (temp / "dispatch_stack.inc").write_text(implementation)
        binary = temp / "stack_test"
        flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if args.sanitize else []
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        *flags, "-I", temp, "-I", arch, "-I", root / "src/kernel/include",
                        "-I", root / "src/shared/include", Path(__file__).with_suffix(".cpp"),
                        "-o", binary], check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    main()
