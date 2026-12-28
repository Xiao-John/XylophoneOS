#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the real x86-64 kernel linker's callback rule with and without GC."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "scripts"))
from toolchain import tool

script = root / "src/kernel/arch/x86_64/kernel.ld"
entry = '.section .text.entry,"ax"\n.global kernel_entry\nkernel_entry:\n hlt\n'
sections = (".ctors", ".dtors", ".preinit_array", ".init_array", ".fini_array")


def check(temporary, name=""):
    source = entry
    if name:
        source += f'.section {name},"aw"\n.quad kernel_entry\n'
    subprocess.run([tool("as"), "--64", "-o", "probe.o", "-"], input=source, text=True,
                   cwd=temporary, check=True)
    for flags in ([], ["--gc-sections"]):
        result = subprocess.run([tool("ld"), "-T", str(script), *flags, "probe.o", "-o", "probe.elf"],
                                cwd=temporary, text=True, capture_output=True)
        if name:
            if result.returncode == 0 or "unsupported kernel runtime callbacks" not in result.stderr:
                raise AssertionError((name, flags, result.stderr))
        elif result.returncode:
            raise AssertionError(result.stderr)


if __name__ == "__main__":
    with TemporaryDirectory() as work:
        check(work)
        for section in sections:
            check(work, section)
            check(work, section + ".12345")
    print("PASS two clean kernel links and twenty callback refusals")
