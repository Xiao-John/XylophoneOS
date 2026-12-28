# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Test a long-lived signed VM, the local CLI and one ordered XEW1 stream."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import select
import socket
import stat
import statistics
import struct
import subprocess
import time

from aarch64_native_smoke import require, sha256
from build_xew import host, system
from xew_agent_checks import child_output, passed, proof

hello = b"hello from file\n"
running = rb"state=running generation=([0-9A-F-]{36}) pid=(\d+) activity=idle\n"


def invoke(env, *args, rc=0, stdout=None, error=None, trace=False, timeout=15):
    proc = subprocess.run([host, *args], env=dict(env, XEW_TRACE="1" if trace else "0"),
                          input=b"", capture_output=True, timeout=timeout)
    require(proc.returncode == rc and (stdout is None or proc.stdout == stdout)
            and (error in proc.stderr if error else trace or not proc.stderr),
            f"{args[0]}: rc={proc.returncode} stdout={proc.stdout[:160]!r} stderr={proc.stderr[-300:]!r}")
    return proc.stdout, proc.stderr


def pinned(env, line):
    match = re.fullmatch(running, line)
    require(match, f"expected ready resident VM: {line!r}")
    return dict(env, XEW_GENERATION=match[1].decode())


def force_cleanup(env):
    subprocess.run([host, "stop", "--force"], env=env, stdin=subprocess.DEVNULL,
                   capture_output=True, timeout=15)


@contextmanager
def idle_instance(env, scratch, report):
    # A second machine can use the same read-only ESP while the cold suite
    # runs on its own disk. The idle interval spans the old 30 s header timeout.
    directory = scratch / ("resident instance " + "a" * 90)
    resident = dict(env, XEW_INSTANCE=str(directory), XEW_IDLE_SECONDS="0")
    invoke(resident, "status", stdout=b"state=absent\n")
    invoke(resident, "last-exit", rc=1, stdout=b"", error=b"no managed run")
    require(not directory.exists(), "status provisioned an absent VM")
    ready, _ = invoke(resident, "start", timeout=35)
    bound = pinned(resident, ready)
    data = {"idle_generation": bound["XEW_GENERATION"]}
    report["resident"] = data
    try:
        before = time.monotonic()
        yield
        data["idle_ms"] = round(1000 * (time.monotonic() - before))
        require(data["idle_ms"] >= 30000, "idle interval did not span the old receive timeout")
        invoke(bound, "status", stdout=ready)
        invoke(bound, "last-exit", rc=1, stdout=b"", error=b"busy")
        _, trace = invoke(bound, "ping", stdout=b"pong\n", trace=True)
        require(trace.endswith(b" sequence=2\n"), f"idle stream was replaced: {trace!r}")
        invoke(resident, "start", rc=1, stdout=b"", error=b"busy")
        invoke(bound, "resume", rc=1, stdout=b"", error=b"invalid_state")
        paused = ready.replace(b"state=running", b"state=paused")
        invoke(bound, "pause", stdout=paused)
        invoke(bound, "pause", rc=1, stdout=b"", error=b"invalid_state")
        invoke(bound, "status", stdout=paused)
        invoke(bound, "exec", "hello", rc=1, stdout=b"", error=b"invalid_state paused")
        invoke(bound, "resume", stdout=ready)
        _, trace = invoke(bound, "exec", "hello", stdout=hello, trace=True)
        require(trace.endswith(b" sequence=3\n"), f"rejected operations advanced XEW1: {trace!r}")
        invoke(bound, "pause", stdout=paused)
        stopped, _ = invoke(bound, "stop")
        require(stopped == f"state=stopped generation={bound['XEW_GENERATION']} sync=confirmed\n".encode(),
                f"stop did not resume, sync and stop: {stopped!r}")
        invoke(resident, "status", stdout=b"state=stopped\n")
        data["paused_exit"] = exit_check(bound, "resident", "agent_stop", "confirmed", 0)
        invoke(bound, "ping", rc=1, stdout=b"", error=b"stale generation")
        invoke(resident, "stop", rc=1, stdout=b"", error=b"invalid_state")
        passed(report, "isolated_resident_idle_pause_resume_and_graceful_stop")
    finally:
        force_cleanup(bound)


def exit_check(env, mode, reason, sync, status):
    output, _ = invoke(env, "last-exit")
    expected = (f"mode={mode} reason={reason} sync={sync} vm_status={status} time_ns=").encode()
    require(expected in output and re.fullmatch(rb"generation=[A-F0-9-]{36} .+ time_ns=\d+\n", output),
            f"bad exit record: {output!r}")
    if "XEW_GENERATION" in env:
        require(output.startswith(f"generation={env['XEW_GENERATION']} ".encode()), "exit identity changed")
    record = Path(env["XEW_INSTANCE"]) / "last_exit.json"
    require(stat.S_IMODE(record.stat().st_mode) == 0o600, "exit record permissions")
    return output.strip().decode()


def socket_path(env):
    identity = (Path(env["XEW_INSTANCE"]) / "machine.id").stat()
    return Path(f"/tmp/xew-{os.geteuid()}/{identity.st_dev}-{identity.st_ino}.sock")


def endpoint_checks(env):
    endpoint = socket_path(env)
    require(stat.S_IMODE(endpoint.parent.stat().st_mode) == 0o700 and
            stat.S_IMODE(endpoint.stat().st_mode) == 0o600 and endpoint.is_socket(), "local socket mode")
    with socket.socket(socket.AF_UNIX) as partial:
        partial.settimeout(5)
        partial.connect(str(endpoint))
        partial.sendall(b"\x40\0")
        # A stalled writer must not block the VM or another status request.
        invoke(env, "status")
        for bad in (struct.pack("<I", 131073), struct.pack("<I", 1) + b"{"):
            with socket.socket(socket.AF_UNIX) as stream:
                stream.settimeout(5)
                stream.connect(str(endpoint))
                stream.sendall(bad)
                with stream.makefile("rb") as source:
                    length, = struct.unpack("<I", source.read(4))
                    require(length < 4096, "unbounded rejection")
                    reply = json.loads(source.read(length))
                    require(reply["status"] == 2 and "invalid_config" in reply["message"], "control validation")
    return endpoint


def timing(env):
    durations = []
    for _ in range(5):
        start = time.monotonic_ns()
        invoke(env, "exec", "hello", stdout=hello)
        durations.append(round((time.monotonic_ns() - start) / 1e6, 2))
    return {"samples_ms": durations, "median_ms": statistics.median(durations)}


def exercise(env, scratch, output, report):
    data = report["resident"]
    instance = Path(env["XEW_INSTANCE"])
    before = [(instance / n).stat().st_ino for n in ("machine.id", "efi.store", "work.img")]
    data["cold_hello"] = timing(env)
    data["cold_exit"] = exit_check(env, "command", "agent_stop", "confirmed", 0)
    log = output / "resident_serial.log"
    data["trace"] = log.name
    with log.open("wb") as errors, subprocess.Popen(
            [host, "serve"], env=dict(env, XEW_TRACE="1"), stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=errors) as server:
        try:
            require(select.select([server.stdout], [], [], 25)[0], "foreground VM did not become ready")
            ready = server.stdout.readline()
            bound = pinned(env, ready)
            data["foreground_generation"] = bound["XEW_GENERATION"]
            require(f"pid={server.pid} ".encode() in ready, "foreground identity changed")
            endpoint = endpoint_checks(bound)
            invoke(bound, "run", rc=1, stdout=b"", error=b"busy")
            invoke(bound, "query", stdout=(f"profile=apple_vz_aarch64_v1 isa=aarch64 protocol=XEW1 "
                   f"build={report['system']['build_id']} capabilities=ping,query,exec,import,export,shutdown,console,stdin "
                   "max_file=61440 max_stdin=61440\n").encode())
            data["resident_hello"] = timing(bound)
            print(f"[xew] hello median: cold {data['cold_hello']['median_ms']} ms, "
                  f"resident {data['resident_hello']['median_ms']} ms", flush=True)
            # Exercise multiple process and pipe slot lifetimes in the same kernel.
            for _ in range(65):
                invoke(bound, "exec", "hello", stdout=hello)
            invoke(bound, "exec", "missing", rc=127, stdout=b"", error=b"launch_failed")
            invoke(bound, "exec", "fault", rc=126, stdout=b"[fault] testing protected memory\n",
                   error=b"outcome=faulted")
            invoke(bound, "exec", "probe", "overflow", rc=125, stdout=b"", error=b"output_limit")
            binary = bytes(range(256)) * 96
            _, err = invoke(bound, "exec", "probe", "streams", rc=249, stdout=binary, error=b"exit_code=-7")
            require(err.startswith(binary), "resident stderr differed from the guest stream")
            invoke(bound, "exec", "probe", "normal", stdout=child_output)
            local = scratch / "resident proof"
            invoke(bound, "export", "proof.txt", local, stdout=b"")
            require(local.read_bytes() == proof, "warm-session program file mismatch")
            # All 0xff is the worst case for slash expansion in base64 JSON.
            source, target = scratch / "resident source", scratch / "resident target"
            source.write_bytes(b"\xff" * 61440)
            invoke(bound, "import", source, "warm.bin", stdout=b"")
            invoke(bound, "export", "warm.bin", target, stdout=b"")
            require(source.read_bytes() == target.read_bytes(), "resident maximum payload")
            data["resident_file_sha256"] = sha256(target)
            invoke(bound, "status", stdout=ready)
            stopped, _ = invoke(bound, "stop")
            require(b"sync=confirmed" in stopped and server.wait(timeout=8) == 0, "foreground stop failed")
            require(not endpoint.exists(), "foreground endpoint leaked")
            data["foreground_exit"] = exit_check(bound, "resident", "agent_stop", "confirmed", 0)
        finally:
            if server.poll() is None:
                server.terminate()
                try:
                    server.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait(timeout=5)
    trace = log.read_bytes()
    started = re.findall(rb"\[process\] event=started pid=(\d+) parent=2", trace)
    reaped = re.findall(rb"\[task\] event=reclaimed pid=(\d+) pages=", trace)
    require(len(started) == 74 and len(set(started)) == len(started) and started == reaped,
            f"expected 74 different children, got {len(started)} starts and {len(reaped)} reaps")
    require(trace.count(b"event=kernel_enter") == 1 and trace.count(b"event=ready count=4") == 1 and
            b"reason=agent_stop sync=confirmed" in trace and b"[panic]" not in trace, "resident lifecycle")
    data["children_started_and_reaped"] = len(started)
    data["first_and_last_pid"] = [int(started[0]), int(started[-1])]
    after = scratch / "cold readback"
    invoke(env, "export", "warm.bin", after, stdout=b"")
    require(sha256(after) == data["resident_file_sha256"] and
            before == [(instance / n).stat().st_ino for n in ("machine.id", "efi.store", "work.img")],
            "cold readback or file identity failed")
    passed(report, "resident_ordering_74_reaps_maximum_file_and_cold_readback")
    for disconnect in (False, True):
        ready, _ = invoke(env, "start", timeout=35)
        bound = pinned(env, ready)
        try:
            old = dict(env, XEW_GENERATION=data["foreground_generation"])
            invoke(old, "stop", rc=1, stdout=b"", error=b"stale generation")
            invoke(old, "exec", "hello", rc=1, stdout=b"", error=b"stale generation")
            invoke(bound, "status", stdout=ready)
            with subprocess.Popen([host, "exec", "spin"], env=bound, stdin=subprocess.DEVNULL,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) as client:
                try:
                    deadline = time.monotonic() + 8
                    while b"activity=busy" not in invoke(bound, "status")[0]:
                        require(time.monotonic() < deadline and client.poll() is None, "spin never became active")
                    for operation in ("pause", "stop", "ping"):
                        invoke(bound, operation, rc=1, stdout=b"", error=b"busy")
                    if disconnect:
                        client.terminate()
                        client.wait(timeout=5)
                    else:
                        stopped, _ = invoke(bound, "stop", "--force")
                        stdout, stderr = client.communicate(timeout=5)
                        require(b"sync=unconfirmed" in stopped and client.returncode == 125 and not stdout
                                and b"sync=unconfirmed" in stderr, "force stop failed to fail the active command")
                finally:
                    if client.poll() is None:
                        client.kill()
                        client.wait(timeout=5)
            deadline = time.monotonic() + 8
            while invoke(env, "status")[0] != b"state=stopped\n":
                require(time.monotonic() < deadline, "resident remained active after interruption")
            if disconnect:
                data["disconnected_exit"] = exit_check(bound, "resident", "channel_failure", "unconfirmed", 125)
            else:
                data["forced_exit"] = exit_check(bound, "resident", "forced_stop", "unconfirmed", 143)
        finally:
            force_cleanup(bound)
    invoke(env, "exec", "hello", stdout=hello)
    passed(report, "stale_generation_busy_force_client_loss_and_reopen")
    interrupted_exit(env, report)


def interrupted_exit(env, report):
    # SIGKILL cannot run a delegate or remove the old socket. A fresh process
    # must report this exact generation as incomplete, then recover the lock.
    with subprocess.Popen([host, "serve"], env=env, stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as server:
        try:
            require(select.select([server.stdout], [], [], 25)[0], "resident startup timeout")
            lost = pinned(env, server.stdout.readline())
            endpoint = socket_path(env)
            require(endpoint.is_socket(), "no endpoint to recover")
        finally:
            server.kill()
            server.wait(timeout=10)
    require(endpoint.is_socket(), "lost service did not leave a socket")
    data = report["resident"]
    data["interrupted_exit"] = exit_check(lost, "resident", "incomplete", "unconfirmed", "unknown")
    fresh = pinned(env, invoke(env, "start", timeout=35)[0])
    try:
        invoke(lost, "stop", rc=1, stdout=b"", error=b"stale generation")
        invoke(fresh, "exec", "hello", stdout=hello)
        invoke(fresh, "stop")
        data["recovered_exit"] = exit_check(fresh, "resident", "agent_stop", "confirmed", 0)
        invoke(lost, "last-exit", rc=1, stdout=b"", error=b"stale generation")
        require(not endpoint.exists(), "recovered socket leaked")
    finally:
        force_cleanup(fresh)
    passed(report, "crash_record_stale_socket_recovery_and_later_sync")
