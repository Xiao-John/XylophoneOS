#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise actual XEW topology, shared-address-space scheduling and automatic sleep."""

import argparse
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import tempfile
import time

from aarch64_native_smoke import require, sha256
from build_xew import root, system
from xew_console_checks import terminal
from xew_macos_smoke import binding
from xew_resident_checks import exit_check, force_cleanup, hello, invoke, pinned


def sleep_check(env, output, report):
    ready, _ = invoke(env, "start", timeout=35)
    bound = pinned(env, ready)
    asleep = ready.replace(b"running", b"asleep")
    paused = ready.replace(b"running", b"paused")

    def await_sleep():
        end = time.monotonic() + 6
        while time.monotonic() < end:
            if invoke(bound, "status")[0] == asleep:
                return
            time.sleep(.2)
        raise AssertionError("resident did not go to sleep")

    try:
        await_sleep()
        invoke(bound, "status", stdout=asleep)
        begin = time.monotonic_ns()
        invoke(bound, "exec", "hello", stdout=hello)
        report["wake_exec_ns"] = time.monotonic_ns() - begin
        invoke(bound, "status", stdout=ready)
        await_sleep()
        invoke(bound, "pause", stdout=paused)
        invoke(bound, "exec", "hello", rc=1, error=b"invalid_state paused")
        invoke(bound, "resume", stdout=ready)
        with terminal(bound, output, report["sessions"], "shell") as shell:
            shell.expect(b"xsh> ")
            time.sleep(1.5)
            invoke(bound, "status", stdout=ready.replace(b"idle", b"console"))
        time.sleep(1.5)
        invoke(bound, "status", stdout=ready.replace(b"idle", b"detached"))
        invoke(bound, "exec", "hello", stdout=hello)
        await_sleep()
        require(b"sync=confirmed" in invoke(bound, "stop")[0], "asleep shutdown")
        report["idle"] = "status wake manual_pause resume attached detached sync_stop"
    finally:
        force_cleanup(env)


def release_check(env, report):
    profile = dict(env, XEW_IDLE_SECONDS="1", XEW_IDLE_ACTION="stop")
    bound = pinned(profile, invoke(profile, "start", timeout=35)[0])
    try:
        end = time.monotonic() + 8
        while time.monotonic() < end:
            if invoke(profile, "status")[0] == b"state=stopped\n":
                break
            time.sleep(.2)
        report["released"] = exit_check(bound, "resident", "agent_stop", "confirmed", 0)
        invoke(bound, "ping", rc=1, error=b"stale generation")
        invoke(env, "exec", "threads", "exit", rc=37, timeout=40)
    finally:
        force_cleanup(profile)


def sample(bound, *mode):
    begin = time.monotonic_ns()
    out, _ = invoke(bound, "exec", "threads", *mode, timeout=40)
    elapsed = time.monotonic_ns() - begin
    match = re.fullmatch(rb"XEW_THREADS (\d+) 8 (\d+) (\d+)\n", out)
    require(match, f"invalid thread report {out!r}")
    pid, cpu, wall = map(int, match.groups())
    require(cpu > 0 and 0 < wall < elapsed * 1.15, "invalid timers")
    return dict(pid=pid, host_ns=elapsed, guest_ns=wall, user_ns=cpu, overlap=cpu / elapsed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--max-cpus", type=int, default=16, choices=range(5, 17))
    parser.add_argument("--memory", type=int, default=4096)
    parser.add_argument("--paired", type=int, choices=range(2, 17),
                        help="only time 1/N/N/1 vCPUs at a fixed 1024 MiB")
    args = parser.parse_args()
    output = args.output
    output.mkdir(parents=True)
    source = root / "tests/fixtures/xew/parallel_threads.cpp"
    report = dict(system=binding(), source=sha256(source), runner=sha256(Path(__file__)),
                  sessions=[], runs=[], boots=[])
    with tempfile.TemporaryDirectory() as directory:
        scratch = Path(directory)
        probe = scratch / "threads.elf"
        subprocess.run(["python3", system / "sdk/xos_cxx.py", source, "-o", probe], check=True)
        report["elf"] = sha256(probe)
        env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
        env.update(XEW_SYSTEM=str(system), XEW_INSTANCE=str(scratch / "vm"))
        invoke(dict(env, XEW_IDLE_ACTION="bad"), "serve", rc=1, error=b"invalid_config")
        for n in ("-1", "86401", "bad"):
            invoke(dict(env, XEW_IDLE_SECONDS=n), "serve", rc=1, error=b"invalid_config")
        boots = [] if args.paired else [(0, 0), (1, 512), (args.max_cpus, args.memory)]
        for count, mib in boots:
            profile = dict(env, XEW_CPUS=str(count), XEW_MEMORY_MIB=str(mib)) if count else env
            _, trace = invoke(profile, "exec", "hello", trace=True, stdout=hello, timeout=40)
            cpus, ram = map(int, re.search(rb"cpus=(\d+) memory_mib=(\d+)", trace).groups())
            require((not count or (count, mib) == (cpus, ram)) and
                    f"online={cpus} placement=thread".encode() in trace and b"sync=confirmed" in trace,
                    "topology mismatch")
            pages = int(re.search(rb"event=initialized pages=(\d+)", trace)[1])
            require(pages >= (ram - 64) * 256, "RAM missing")
            report["boots"].append(dict(cpus=cpus, mib=ram, pages=pages))
        invoke(env, "import", probe, "threads", timeout=40)
        matrix = [1, args.paired, args.paired, 1] if args.paired else [1, min(args.max_cpus, 8), args.max_cpus, 0, 1]
        for count in matrix:
            profile = dict(env, XEW_IDLE_SECONDS="0")
            if count:
                profile.update(XEW_CPUS=str(count), XEW_MEMORY_MIB="1024")
            bound = pinned(profile, invoke(profile, "start", timeout=35)[0])
            try:
                row = dict(cpus=count or report["boots"][0]["cpus"], automatic=not count, **sample(bound))
                report["runs"].append(row)
                print(row, flush=True)
                if not count:
                    report["vm_changes"] = sample(bound, "stress")
                    for _ in range(10):
                        invoke(bound, "exec", "threads", "exit", rc=37)
                        invoke(bound, "exec", "threads", "fault", rc=126, error=b"outcome=faulted")
                    report["exit_fault_pairs"] = 10
                    invoke(bound, "exec", "hello", stdout=hello)
                require(b"sync=confirmed" in invoke(bound, "stop")[0], "sync failed")
            finally:
                force_cleanup(profile)
        require(max(r["overlap"] for r in report["runs"]) > 1.5, "no user execution overlap")
        if args.paired:
            means = [statistics.mean(row["host_ns"] for row in report["runs"] if row["cpus"] == n)
                     for n in (1, args.paired)]
            report["paired"] = dict(memory_mib=1024, means_ns=means, ratio=means[0] / means[1])
        else:
            sleep_check(dict(env, XEW_IDLE_SECONDS="1"), output, report)
            release_check(env, report)
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
