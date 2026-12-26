# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the native and execution-domain return predicates with a mock page table."""
import os
from pathlib import Path
import subprocess
import tempfile

from kernel_process_wait_race_test import definition

root = Path(__file__).resolve().parents[1]


def main():
    arch = root / "src/kernel/arch/x86_64"
    tasks = (arch / "tasks.cpp").read_text()
    domain = (arch / "execution_domain.inc").read_text()
    start = tasks.index("constexpr u32 user_code_selector")
    checks = tasks[start:tasks.index("enum class task_state", start)]
    checks += definition(tasks, "bool space_range_ok(")
    checks += definition(tasks, "bool valid_user_return(const process_record* task, const interrupt_frame& frame) {")
    checks += definition(domain, "bool domain_return_valid(")
    with tempfile.TemporaryDirectory(prefix="xos_return_") as folder:
        temp = Path(folder)
        (temp / "return_checks.inc").write_text(checks)
        binary = temp / "return_test"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        "-I", temp, "-I", arch, "-I", root / "src/kernel/include",
                        "-I", root / "src/shared/include", Path(__file__).with_suffix(".cpp"),
                        "-o", binary], check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    main()
