#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise pressure transitions on a real VZ guest using process-local test events."""

import argparse
import json
import os
from pathlib import Path
import select
import signal
import subprocess
import tempfile
import time

from aarch64_native_smoke import require, sha256
from build_xew import host, package, root, system
from xew_balloon_footprint import machines, sample
from xew_console_checks import terminal
from xew_macos_smoke import binding
from xew_resident_checks import exit_check, hello, invoke, pinned


def instrument(tmp):
    # Keep the real listener. Only the temporary executable can inject events.
    files = sorted((package / "Sources/xew").glob("*.swift"))
    session = package / "Sources/xew/resident_session.swift"
    files.remove(session)
    src = session.read_text()
    marker = "    private func observe_pressure() {"
    require(src.count(marker) == 1, "pressure callback changed")
    fixture = tmp / session.name
    fixture.write_text(src.replace(marker, """
    private var triggers: [DispatchSourceSignal] = []
    private func observe_pressure() {
        let events: [(Int32, DispatchSource.MemoryPressureEvent)] =
            [(SIGUSR1, .normal), (SIGUSR2, .warning), (SIGWINCH, .critical)]
        for (number, event) in events {
            signal(number, SIG_IGN)
            if pressure_policy == "off" { continue }
            let trigger = DispatchSource.makeSignalSource(signal: number, queue: .main)
            trigger.setEventHandler { [weak self] in self?.pressure_changed(event) }
            trigger.activate()
            triggers.append(trigger)
        }
"""))
    exe = tmp / "xew"
    subprocess.run(["swiftc", "-swift-version", "6", "-parse-as-library", *files, fixture,
                    "-target", "arm64-apple-macosx13.0", "-o", exe], check=True)
    subprocess.run(["codesign", "--force", "--sign", "-", "--entitlements",
                    package / "xew.entitlements", exe], check=True)
    return exe


def until(check):
    deadline = time.monotonic() + 20
    while not check():
        require(time.monotonic() < deadline, "pressure transition timeout")
        time.sleep(.08)


def exercise(env, exe, output, policy):
    env = dict(env, XEW_MEMORY_PRESSURE=policy)
    known = machines()
    server = subprocess.Popen([exe, "serve"], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE)
    result = {"terminal": []}
    try:
        require(select.select([server.stdout], [], [], 35)[0], "no readiness")
        ready = server.stdout.readline()
        bound = pinned(env, ready)
        pid, = machines() - known

        def read():
            return dict(field.split("=") for field in invoke(bound, "memory")[0].decode().split())

        def notify(level):
            server.send_signal({1: signal.SIGUSR1, 2: signal.SIGUSR2, 4: signal.SIGWINCH}[level])
            until(lambda: int(read()["pressure"]) == (1 if policy == "off" else level))

        def asleep():
            return invoke(bound, "status")[0].startswith(b"state=asleep ")

        if policy == "auto":
            invoke(bound, "pause")
            notify(4)
            time.sleep(1.3)
            require(invoke(bound, "status")[0].startswith(b"state=paused "), "manual pause lost")
            notify(1)
            invoke(bound, "resume", stdout=ready)
            notify(2)
            notify(1)
            time.sleep(1.3)
            invoke(bound, "status", stdout=ready)
            with terminal(bound, output, result["terminal"], "pressure") as shell:
                shell.expect(b"xsh> ")
                notify(4)
                time.sleep(1.3)
                shell.command("stats")
            time.sleep(1.3)
            require(b"activity=detached" in invoke(bound, "status")[0], "detached Xsh lost")
            notify(1)
            invoke(bound, "exec", "hello", stdout=hello)
            notify(2)
            until(asleep)
            result["warning"] = read()
            require(result["warning"]["memory_mib"] == "512", "warning target")
            notify(1)
            invoke(bound, "exec", "hello", stdout=hello)
            require(read()["memory_mib"] == "1024", "working set not restored")
            invoke(bound, "status", stdout=ready)
            # The worker holds committed pages for three seconds. An event
            # during that interval must not race the active agent stream.
            probe = output / "touch.elf"
            source = root / "tests/fixtures/xew/balloon_touch.cpp"
            subprocess.run(["python3", system / "sdk/xos_cxx.py", source, "-o", probe], check=True)
            result["worker"] = {"source": sha256(source), "elf": sha256(probe)}
            invoke(bound, "import", probe, "touch")
            with subprocess.Popen([host, "exec", "touch"], env=bound, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE) as process:
                until(lambda: b"activity=busy" in invoke(bound, "status")[0])
                notify(4)
                time.sleep(1.3)
                require(process.poll() is None and read()["memory_mib"] == "1024", "interrupted worker")
                notify(1)
                out, err = process.communicate(timeout=30)
                require(process.returncode == 0 and out == b"touch done\n" and not err, "worker exit")
            result["worker"]["exit"] = process.returncode
            payload = output / "payload"
            payload.write_bytes(b"persistent pressure check\n")
            invoke(bound, "import", payload, "persist")
            notify(2)
            until(asleep)
            result["before_stop"] = sample(pid, time.monotonic_ns())
            notify(4)
            require(server.wait(timeout=20) == 0, "critical stop")
            until(lambda: pid not in machines())
            result["vz_process_exited"] = True
            result["exit"] = exit_check(bound, "resident", "agent_stop", "confirmed", 0)
            invoke(env, "export", "persist", output / "restored", timeout=40)
            require(payload.read_bytes() == (output / "restored").read_bytes(), "work disk mismatch")
            result["restored"] = sha256(payload)
        else:
            notify(4)
            if policy == "balloon":
                until(asleep)
                require(read()["memory_mib"] == "512", "critical balloon")
            else:
                time.sleep(1.3)
                invoke(bound, "status", stdout=ready)
                require(read()["memory_mib"] == "1024", "opt out")
            result["critical"] = read()
            notify(1)
            invoke(bound, "exec", "hello", stdout=hello)
            require(b"sync=confirmed" in invoke(bound, "stop")[0] and server.wait(timeout=10) == 0, "stop")
        return result
    finally:
        if server.poll() is None:
            server.terminate()
            server.wait(timeout=20)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    report = dict(system=binding(), runner=sha256(Path(__file__)))
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        exe = instrument(tmp)
        report["instrumented_host"] = sha256(exe)
        env = {k: v for k, v in os.environ.items() if not k.startswith("XEW_")}
        env.update(XEW_SYSTEM=str(system), XEW_INSTANCE=str(tmp / "vm"), XEW_IDLE_SECONDS="0",
                   XEW_MEMORY_MIB="1024")
        for policy in ("auto", "balloon", "off"):
            report[policy] = exercise(env, exe, args.output, policy)
    require(report["system"] == binding(), "inputs changed")
    (args.output / "pressure.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
