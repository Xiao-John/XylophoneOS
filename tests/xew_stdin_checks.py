# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise real stdin pipes in one-shot, resident and old-style XEW command flows."""

import base64
import hashlib
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import time

from aarch64_native_smoke import require
from build_xew import host, system
from xew_agent_checks import passed, verify_trace
from xew_resident_checks import exit_check, force_cleanup, hello, invoke, pinned, socket_path

binary = bytes(range(256)) * 240
wide_args = ["probe", "boundary", *(["X" * 255] * 18)]
wide_limit = 65536 - 8 - sum(len(arg.encode()) + 1 for arg in wide_args)


def local_checks(env, report):
    for args, data in (([], b""), (["--"], b""), (["cat"], binary + b"!"),
                       (wide_args, binary[:wide_limit + 1])):
        result = subprocess.run([host, "exec", "-i", *args], input=data, capture_output=True,
                                env=env, timeout=8)
        require(result.returncode == 2 and not result.stdout and not Path(env["XEW_INSTANCE"]).exists(),
                f"stdin accepted before provisioning: {result.returncode}")
        require((f"exceeds {wide_limit if args == wide_args else 61440} bytes".encode()
                 if data else b"usage:") in result.stderr, f"wrong stdin rejection: {result.stderr!r}")
    # Read errors must not be converted to a successful zero-length input.
    fd = os.open(system, os.O_RDONLY | os.O_DIRECTORY)
    try:
        result = subprocess.run([host, "exec", "-i", "cat"], stdin=fd, capture_output=True,
                                env=env, timeout=8)
        require(result.returncode == 1 and b"disk_io reading stdin" in result.stderr and not result.stdout
                and not Path(env["XEW_INSTANCE"]).exists(), f"stdin read error: {result!r}")
    finally:
        os.close(fd)
    passed(report, "stdin_size_argv_and_read_errors_before_provisioning")


def invalid_frames(env):
    # Bypass only the CLI encoder to exercise the guest's own argv boundary.
    argv = struct.pack("<I", 1) + b"cat\0"
    for payload in (b"", b"\xff" * 4, struct.pack("<I", 9) + argv + b"\0",
                    struct.pack("<I", 8) + argv + binary + b"!"):
        body = json.dumps({"version": 1, "action": "perform", "operation": 8,
                           "payload": base64.b64encode(payload).decode(),
                           "generation": env["XEW_GENERATION"]}).encode()
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(8)
            sock.connect(str(socket_path(env)))
            sock.sendall(struct.pack("<I", len(body)) + body)
            with sock.makefile("rb") as stream:
                length, = struct.unpack("<I", stream.read(4))
                require(0 < length < 4096, "unbounded rejection")
                reply = json.loads(stream.read(length))
            frame = base64.b64decode(reply["frame"], validate=True)
            require(reply["status"] == 0 and frame == struct.pack(
                "<4sIIIQQI", b"XEW1", 1, 0x80000008, 0, reply["sequence"], 32, 1) + bytes(28),
                "malformed input was not rejected by the guest")


def exercise(env, output, report):
    rows = []
    data = report["stdin"] = {"commands": rows, "wide_limit": wide_limit}

    def check(name, args, source, expected, errors=b"", rc=0, *, instance=env, redirect=True):
        start = time.monotonic()
        result = subprocess.run([host, "exec", *(["-i"] if redirect else []), *args],
                                input=source, capture_output=True, env=instance, timeout=55)
        row = {"name": name, "redirected": redirect, "exit": result.returncode,
               "elapsed_ms": round(1000 * (time.monotonic() - start))}
        for key, content in (("stdin", source), ("stdout", result.stdout), ("stderr", result.stderr)):
            row[key + "_bytes"] = len(content)
            row[key + "_sha256"] = hashlib.sha256(content).hexdigest()
        rows.append(row)
        require((result.returncode, result.stdout, result.stderr) == (rc, expected, errors),
                f"{name}: {row}, stderr tail={result.stderr[-200:]!r}")
        row["status"] = "passed"

    check("cold_binary", ["cat"], binary, binary)
    data["cold_exit"] = exit_check(env, "command", "agent_stop", "confirmed", 0)
    check("default_eof", ["cat"], binary, b"", redirect=False)
    check("empty", ["cat"], b"", b"")
    check("missing", ["missing"], binary, b"", b"xew: agent launch_failed\n", 127)
    check("fault", ["fault"], binary, b"[fault] testing protected memory\n",
          b"xew: guest pid=5 outcome=faulted code=0\n", 126)
    passed(report, "stdin_cold_binary_default_eof_empty_launch_and_fault")
    ready = invoke(env, "start", timeout=35)[0]
    bound = pinned(env, ready)
    data["generation"] = bound["XEW_GENERATION"]
    try:
        invalid_frames(bound)
        invoke(bound, "status", stdout=ready)
        check("maximum_frame", wide_args, binary[:wide_limit], b"", instance=bound)
        for count in (1, 4095, 4096, 4097, 61440):
            check(f"resident_{count}", ["cat"], binary[:count], binary[:count], instance=bound)
        check("all_ff", ["cat"], b"\xff" * 61440, b"\xff" * 61440, instance=bound)
        check("alternating_pipes", ["probe", "duplex"], binary, binary[:32752], binary[:32752], 23,
              instance=bound)
        check("child_closed", ["probe", "close"], binary, binary[:8193], b"stdin closed\n", 37, instance=bound)
        check("output_limit", ["probe", "overflow"], binary, b"", b"xew: agent output_limit\n", 125,
              instance=bound)
        invoke(bound, "import", system / "user_hello.elf", "-i")
        check("literal_name", ["--", "-i"], binary, hello, redirect=False, instance=bound)
        check("literal_name_redirected", ["--", "-i"], binary, hello, instance=bound)
        invoke(bound, "status", stdout=ready)
        require(b"sync=confirmed" in invoke(bound, "stop")[0], "resident stdin stop")
        data["resident_exit"] = exit_check(bound, "resident", "agent_stop", "confirmed", 0)
        passed(report, "stdin_resident_full_frame_three_pipes_early_close_and_reuse")
    finally:
        force_cleanup(bound)
    # An unread, full input pipe must not suspend the guest process deadline.
    trace = output / "stdin_timeout_serial.log"
    result = subprocess.run([host, "exec", "-i", "spin"], input=binary, capture_output=True,
                            env=dict(env, XEW_TRACE="1"), timeout=60)
    trace.write_bytes(result.stderr)
    require(result.returncode == 125 and not result.stdout and b"timeout guest process" in result.stderr,
            f"stdin timeout: {result.stderr[-400:]!r}")
    verify_trace(result.stderr, report["system"]["build_id"], clean=False)
    data["timeout_trace"] = trace.name
    data["timeout_exit"] = exit_check(env, "command", "channel_failure", "unconfirmed", 125)
    invoke(env, "exec", "hello", stdout=hello)
    passed(report, "stdin_unread_pipe_deadline_and_reopen")
