#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run four independent, fixed-work native processes on a real Apple VZ machine."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

from aarch64_native_smoke import prepare, require, resources, sha256, xsh
from build_xew import host, root, system
from xew_macos_smoke import binding, session
from xew_resident_checks import hello, invoke


def batch(guest):
    begin = len(guest.output)
    start = time.monotonic_ns()
    pids = []
    for _ in range(4):
        response = xsh(guest, "spawn-file /xew/parallel", b"[loader] started pid=")
        pids.append(int(re.search(rb"started pid=(\d+)", response)[1]))
    for pid in pids:
        xsh(guest, f"wait {pid}", f"[wait] pid={pid} kind=exited code=0".encode(), timeout=60)
    wall = time.monotonic_ns() - start
    workers = [list(map(int, row)) for row in re.findall(
        rb"XEW_CPU (\d+) (\d+) (\d+) (\d+) (\d+)", guest.output[begin:])]
    require(len(set(pids)) == 4 and sorted(row[0] for row in workers) == sorted(pids), "missing workers")
    require(all(row[1] == 2090687213896520143 and row[2] > 0 and row[4] > row[3] for row in workers),
            "wrong result or invalid CPU counters")
    elapsed = max(row[4] for row in workers) - min(row[3] for row in workers)
    require(0 < elapsed < wall * 1.15, "guest wall clock advanced per CPU")
    return {"workers": workers, "host_ns": wall, "guest_ns": elapsed,
            "user_cpu_per_host_second": sum(row[2] for row in workers) / wall}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cpus", type=int, nargs="+", choices=range(1, 5), default=[1, 2, 3, 4])
    args = parser.parse_args()
    output = args.output
    output.mkdir(parents=True, exist_ok=False)
    source = root / "tests/fixtures/xew/parallel.cpp"
    report = {"system": binding(), "boots": [], "runs": [], "runner": sha256(Path(__file__)),
              "source": sha256(source)}
    with tempfile.TemporaryDirectory() as directory:
        scratch = Path(directory)
        probe = scratch / "parallel.elf"
        subprocess.run(["python3", system / "sdk/xos_cxx.py", source, "-o", probe], check=True)
        report["elf"] = sha256(probe)
        env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
        env.update(XEW_SYSTEM=str(system), XEW_INSTANCE=str(scratch / "vm"), XEW_TRACE="0")
        invoke(env, "import", probe, "parallel", stdout=b"", timeout=45)
        rejected = report["rejected"] = []
        for key, value in (("XEW_CPUS", "0"), ("XEW_CPUS", "17"), ("XEW_CPUS", "bad"),
                           ("XEW_MEMORY_MIB", "448"), ("XEW_MEMORY_MIB", "513"), ("XEW_MEMORY_MIB", "49216")):
            invoke(dict(env, **{key: value}), "exec", "hello", rc=1, stdout=b"", error=b"invalid_config")
            rejected.append([key, value])
        pages = report["pages"] = {}
        for mib in (512, 2048):
            _, events = invoke(dict(env, XEW_CPUS="2", XEW_MEMORY_MIB=str(mib)), "exec", "hello",
                               trace=True, stdout=hello, timeout=45)
            require(f"cpus=2 memory_mib={mib}".encode() in events and b"event=runtime online=2 " in events
                    and b"sync=confirmed" in events, "configuration not applied")
            pages[mib] = int(re.search(rb"event=initialized pages=(\d+)", events)[1])
        require(pages[2048] - pages[512] >= 1500 * 256, "additional RAM unavailable to XOS")
        for index, cpus in enumerate(args.cpus):
            profile = dict(env, XEW_CPUS=str(cpus), XEW_MEMORY_MIB="1024")
            name = f"run_{index}_{cpus}"
            with session(output, report, profile, name) as (guest, _):
                guest.expect(f"[smp] event=runtime online={cpus} ".encode())
                for cpu in range(1, cpus):
                    guest.expect(f"[smp] event=user_enter cpu={cpu} ".encode())
                before = prepare(guest)
                row = batch(guest)
                row.update(cpus=cpus, free_pages=before[0])
                require(resources(guest) == before, "worker resources not reclaimed")
                xsh(guest, "sync", b"[files] sync=ok")
                print(name, row, flush=True)
                report["runs"].append(row)
            require(f"cpus={cpus} memory_mib=1024".encode() in (output / (name + "_host.log")).read_bytes(),
                    "wrong host configuration")
        invoke(env, "exec", "hello", stdout=hello, timeout=45)
    require(all(row["user_cpu_per_host_second"] > 1 for row in report["runs"] if row["cpus"] == 4),
            "four CPUs failed to demonstrate overlapping user execution")
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
