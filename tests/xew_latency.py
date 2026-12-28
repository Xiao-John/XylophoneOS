#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure serial XEW command latency on one disposable Apple VZ instance per image."""

import argparse
import base64
import json
import math
import os
from pathlib import Path
import platform
import socket
import statistics
import struct
import subprocess
import tempfile
import time

from aarch64_native_smoke import require, sha256
from build_xew import host
from xew_console_checks import terminal, terminal_session
from xew_macos_smoke import session
from xew_resident_checks import force_cleanup, hello, invoke, pinned, socket_path
from xew_stdin_checks import binary


def control(env):
    payload = struct.pack("<I", 1) + b"hello\0"
    body = json.dumps({"version": 1, "action": "perform", "operation": 3,
                       "payload": base64.b64encode(payload).decode(),
                       "generation": env["XEW_GENERATION"]}).encode()
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(15)
        sock.connect(str(socket_path(env)))
        sock.sendall(struct.pack("<I", len(body)) + body)
        with sock.makefile("rb") as stream:
            length, = struct.unpack("<I", stream.read(4))
            require(0 < length < 4096, "unexpected response size")
            reply = json.loads(stream.read(length))
    frame = base64.b64decode(reply["frame"], validate=True)
    pid, = struct.unpack_from("<Q", frame, 48)
    require(reply["status"] == 0 and pid > 0 and frame == struct.pack(
        "<4sIIIQQIIqQII", b"XEW1", 1, 0x80000003, 0, reply["sequence"], 32 + len(hello),
        0, 1, 0, pid, len(hello), 0) + hello, f"invalid response {frame!r}")


def cat(env):
    result = subprocess.run([host, "exec", "-i", "cat"], env=env, input=binary,
                            capture_output=True, timeout=45)
    require(result.returncode == 0 and result.stdout == binary and not result.stderr, "cat failed")


def shell_hello(sh):
    output = sh.command("exec-file /xew/hello", b"hello from file")
    require(b"xsh: program" not in output and b"wait: error" not in output, "Xsh program failed")


def bench(system, scratch, count, cold):
    env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
    env.update(XEW_INSTANCE=str(scratch / "vm"), XEW_SYSTEM=str(system.resolve()))
    samples = {}
    seed = system / "work_template.seed"
    data = {"esp": sha256(system / "xos-uefi-esp.img"),
            "disk": sha256(seed if seed.exists() else system / "work_template.img"),
            "samples_ns": samples, "load_before": os.getloadavg()}

    def measure(name, run, n=count):
        run()
        times = samples[name] = []
        for _ in range(n):
            start = time.perf_counter_ns()
            run()
            times.append(time.perf_counter_ns() - start)
        print(name, round(statistics.median(times) / 1e6, 3), "ms", flush=True)

    measure("cold_hello", lambda: invoke(env, "exec", "hello", stdout=hello, timeout=45), cold)
    try:
        ready, _ = invoke(env, "start", timeout=35)
        bound = pinned(env, ready)
        data["query"] = invoke(bound, "query")[0].decode().strip()
        measure("status", lambda: invoke(bound, "status", stdout=ready))
        measure("ping", lambda: invoke(bound, "ping", stdout=b"pong\n"))
        measure("control_hello", lambda: control(bound))
        measure("cli_hello", lambda: invoke(bound, "exec", "hello", stdout=hello))
        measure("cli_cat_60k", lambda: cat(bound))
        with terminal(bound, scratch, [], "xsh") as sh:
            sh.expect(b"xsh> ")
            measure("xsh_hello", lambda: shell_hello(sh))
            measure("xsh_sync", lambda: sh.command("sync", b"[files] sync=ok"))
        invoke(bound, "exec", "hello", stdout=hello)
        require(b"sync=confirmed" in invoke(bound, "stop")[0], "stop not confirmed")
    finally:
        force_cleanup(env)
    # Repeat the same terminal exchange on the exclusive console, bypassing
    # resident attachment. Confirm Files sync before sending Ctrl-].
    build_id = data["query"].split("build=")[1].split()[0]
    report = {"boots": [], "system": {"build_id": build_id}}
    with session(scratch, report, dict(env, XEW_TRACE="0"), "exclusive", tty=True) as (guest, _):
        sh = terminal_session(guest.process, guest.fd)
        measure("exclusive_hello", lambda: shell_hello(sh))
        measure("exclusive_sync", lambda: sh.command("sync", b"[files] sync=ok"))
        guest.output.extend(sh.output)
    data["load_after"] = os.getloadavg()
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path, nargs="+")
    parser.add_argument("--count", type=int, default=30)
    parser.add_argument("--cold", type=int, default=3)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    require(min(args.count, args.cold) > 0, "expected positive sample counts")
    result = {"host": sha256(host), "os": platform.mac_ver()[0], "runs": [],
              "runner": sha256(Path(__file__)), "arch": platform.machine(),
              "os_build": subprocess.check_output(["sw_vers", "-buildVersion"], text=True).strip()}
    for image in args.images:
        with tempfile.TemporaryDirectory() as directory:
            result["runs"].append(bench(image, Path(directory), args.count, args.cold))
    require(result["host"] == sha256(host), "host changed during run")
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    summary(result["runs"])


def summary(runs):
    groups = {}
    for run in runs:
        key = run["esp"], run["disk"]
        group = groups.setdefault(key, {})
        for name, values in run["samples_ns"].items():
            group.setdefault(name, []).extend(values)
    for (esp, disk), group in groups.items():
        print(f"esp={esp[:16]} disk={disk[:16]}     n  median(ms)    p95(ms)")
        for name, values in group.items():
            p95 = sorted(values)[math.ceil(0.95 * len(values)) - 1]
            print(f"{name:40} {len(values):3} {statistics.median(values)/1e6:11.3f} {p95/1e6:10.3f}")


if __name__ == "__main__":
    main()
