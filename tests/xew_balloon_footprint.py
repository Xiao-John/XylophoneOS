#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Sample Darwin's VZ process ledger independently of the guest page counters."""

import argparse
import ctypes
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

from aarch64_native_smoke import require, sha256
from build_xew import root, system
from xew_console_checks import terminal
from xew_macos_smoke import binding
from xew_resident_checks import invoke, force_cleanup


def machines():
    lines = subprocess.check_output(["ps", "-Ao", "pid,comm"], text=True).splitlines()
    return {int(line.split()[0]) for line in lines if line.endswith("/com.apple.Virtualization.VirtualMachine")}


def sample(pid, start):
    # Darwin rusage_info_v0 contains a 16-byte UUID followed by ten u64 fields.
    info = (ctypes.c_uint64 * 12)()
    require(ctypes.CDLL(None).proc_pid_rusage(pid, 0, ctypes.byref(info)) == 0, "rusage unavailable")
    return dict(elapsed_ns=time.monotonic_ns() - start, resident_bytes=info[8],
                physical_bytes=info[9], started=info[10])


def guest_mapping(pid):
    # Retain just the aggregate row, without process paths or VM addresses.
    output = subprocess.check_output(["vmmap", "-resident", str(pid)], text=True)
    rows = [row.strip() for row in output.splitlines()
            if re.match(r"^App-Specific Tag 1\s+1\.0G\s", row)]
    require(len(rows) == 1, "missing or ambiguous 1 GiB VZ mapping")
    fields = rows[0].split()
    def mib(value):
        return float(value[:-1]) * {"K": 1 / 1024, "M": 1, "G": 1024}[value[-1]]
    return dict(row=rows[0], resident_mib=mib(fields[4]), dirty_mib=mib(fields[5]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source = root / "tests/fixtures/xew/balloon_touch.cpp"
    report = dict(system=binding(), source=sha256(source), runner=sha256(Path(__file__)), terminal=[])
    args.output.mkdir(parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
        env.update(XEW_SYSTEM=str(system), XEW_INSTANCE=tmp + "/vm", XEW_IDLE_SECONDS="0", XEW_MEMORY_MIB="1024")
        executable = Path(tmp) / "touch.elf"
        subprocess.run(["python3", system / "sdk/xos_cxx.py", source, "-o", executable], check=True)
        report["elf"] = sha256(executable)
        known = machines()
        try:
            ready = invoke(env, "start", timeout=40)[0]
            pid, = machines() - known
            start = time.monotonic_ns()
            report["before"] = sample(pid, start)
            invoke(env, "import", executable, "touch")
            with terminal(env, args.output, report["terminal"], "touch") as shell:
                shell.expect(b"xsh> ")
                # Kernel diagnostic records share the UART with Xsh.
                def transcript(offset):
                    return re.sub(rb"\[smp\] event=user_enter cpu=\d+ pid=\d+\r\r\n", b"", shell.output[offset:])

                pids = []
                for _ in range(4):
                    offset = len(shell.output)
                    shell.command("spawn-file /xew/touch")
                    pids.append(int(re.search(rb"started pid=(\d+)", transcript(offset))[1]))
                for child in pids:
                    offset = len(shell.output)
                    shell.send(f"wait {child}\r")
                    shell.expect(b"xsh> ", start=offset, timeout=90)
                    require(b"program exited with status 0\r\n" in transcript(offset), "worker failed")
                require(transcript(0).count(b"touch done") == 4, "incomplete writes")
            invoke(env, "exec", "hello", stdout=b"hello from file\n")
            report["after_exit"] = sample(pid, start)
            report["mapping_before"] = guest_mapping(pid)
            report["inflate"] = invoke(env, "memory", "512")[0].decode().strip()
            require("loan_pages=131072 " in report["inflate"], "short loan")
            report["samples"] = []
            for delay in (.2, 1, 4, 6):
                time.sleep(delay)
                report["samples"].append(sample(pid, start))
            report["mapping_after"] = guest_mapping(pid)
            delta = report["mapping_before"]["dirty_mib"] - report["mapping_after"]["dirty_mib"]
            report["cleaned_mib"] = round(delta, 2)
            require(delta > 448, f"insufficient backed memory reclaimed: {delta} MiB")
            report["deflate"] = invoke(env, "memory", "1024")[0].decode().strip()
            require("loan_pages=0 " in report["deflate"], "incomplete return")
            report["after_return"] = sample(pid, start)
            require(report["before"]["started"] == report["after_return"]["started"], "different process")
            invoke(env, "status", stdout=ready)
            require(b"sync=confirmed" in invoke(env, "stop")[0], "sync failed")
        finally:
            force_cleanup(env)
    require(report["system"] == binding(), "inputs changed")
    (args.output / "footprint.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
