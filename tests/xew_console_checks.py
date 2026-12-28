# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Attach real macOS terminals to one Xsh and alternate with XEW1 commands."""

from contextlib import contextmanager
import fcntl
import os
import pty
import re
import select
import signal
import subprocess
import sys
import termios
import time

from aarch64_native_smoke import require, sha256
from build_xew import host
from xew_agent_checks import passed
from xew_resident_checks import exit_check, force_cleanup, hello, invoke, pinned


class xew_guest:
    def __init__(self, process, fd):
        self.process = process
        self.fd = fd
        self.output = bytearray()

    def expect(self, expected, *, start=0, timeout=12):
        deadline = time.monotonic() + timeout
        while self.output.find(expected, start) < 0:
            if self.process.poll() is not None or time.monotonic() >= deadline:
                raise AssertionError(f"XEW missing {expected!r}: {self.output[-1000:]!r}")
            if select.select([self.fd], [], [], 0.1)[0]:
                data = os.read(self.fd, 65536)
                require(data, f"console closed waiting for {expected!r}")
                self.output.extend(data)
                require(len(self.output) <= 4 << 20, "unexpected console output volume")


# A job-control shell remains the session leader so Darwin does not revoke
# the PTY before we can read back the exact restored termios.
tty_shell = """
import signal, subprocess, sys, termios
signal.signal(signal.SIGINT, signal.SIG_IGN)
original = termios.tcgetattr(0)
signal.signal(signal.SIGTERM, signal.SIG_IGN)
result = subprocess.run(sys.argv[1:])
if termios.tcgetattr(0) != original: sys.exit(99)
sys.exit(result.returncode)
"""


def controlling_terminal():
    os.setsid()
    fcntl.ioctl(0, termios.TIOCSCTTY, 0)


class terminal_session(xew_guest):
    def send(self, line, *markers):
        start = len(self.output)
        data = line.encode() if isinstance(line, str) else line
        require(os.write(self.fd, data) == len(data), "short terminal input")
        for marker in markers:
            self.expect(marker, start=start)
        return bytes(self.output[start:])

    def command(self, line, *markers):
        return self.send(line + "\r", *markers, b"xsh> ")


@contextmanager
def terminal(env, output, rows, name, *, executable=host, cwd=None, bare=False, end="detach"):
    row = {"name": name, "status": "failed", "serial": name + "_serial.log", "bare": bare, "end": end}
    rows.append(row)
    master, slave = pty.openpty()
    original = termios.tcgetattr(slave)
    args = [sys.executable, "-c", tty_shell, executable, *([] if bare else ["attach"])]
    process = subprocess.Popen(args, env=env, cwd=cwd, stdin=slave, stdout=slave, stderr=slave,
                               preexec_fn=controlling_terminal)
    guest = terminal_session(process, master)
    try:
        guest.expect(b"Ctrl-] detaches this terminal.")
        flags = termios.tcgetattr(slave)
        require(not flags[3] & (termios.ICANON | termios.ECHO) and flags[6][termios.VINTR] == b"\x1d",
                "attached terminal not raw")
        yield guest
        if end == "detach":
            os.write(master, b"\x1d")
        elif end == "term":
            os.killpg(process.pid, signal.SIGTERM)
        # On Darwin a session leader can be held in exit until the PTY
        # master consumes the last diagnostic. Keep draining during wait.
        deadline = time.monotonic() + 8
        while process.poll() is None or select.select([master], [], [], 0)[0]:
            require(time.monotonic() < deadline, f"{name}: terminal did not exit")
            if not select.select([master], [], [], 0.05)[0]:
                continue
            try:
                extra = os.read(master, 8192)
            except OSError:
                break
            if not extra:
                break
            guest.output.extend(extra)
            require(len(guest.output) <= 4 << 20, "excessive terminal output")
        row["exit"] = process.wait(timeout=2)
        expected = {"detach": 0, "term": 143, "forced": 125}[end]
        require(row["exit"] == expected, f"{name}: terminal exit or termios restore failed: {row}")
        if end == "forced":
            require(b"console_closed resident terminal" in guest.output, "lost forced-stop diagnostic")
        # The job-control wrapper checks the exact flags before Darwin revokes
        # its controlling PTY. A revoked slave can no longer answer tcgetattr.
        require(original[3] & termios.ICANON, "PTY did not start in canonical mode")
        require(b"[panic]" not in guest.output and b"event=invalid_user_return" not in guest.output,
                "guest failure in attached terminal")
        row["status"] = "passed"
    finally:
        if process.poll() is None:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except (PermissionError, ProcessLookupError):
                pass  # Already exiting. Release the PTY before waiting.
        os.close(master)
        os.close(slave)
        process.wait(timeout=5)
        (output / row["serial"]).write_bytes(guest.output)
        row["serial_sha256"] = sha256(output / row["serial"])


def rejected(env, message, status=1):
    master, slave = pty.openpty()
    try:
        before = termios.tcgetattr(slave)
        result = subprocess.run([host, "attach"], env=env, stdin=slave, capture_output=True, timeout=6)
        require(result.returncode == status and not result.stdout and message in result.stderr and
                termios.tcgetattr(slave) == before, f"unexpected attachment: {result!r}")
    finally:
        os.close(master)
        os.close(slave)


def recovery(env, instance, report):
    # The agent suite left a real xypm transaction marker on this stopped disk.
    env = dict(env, XEW_INSTANCE=str(instance))
    ready = invoke(env, "start", timeout=35)[0]
    bound = pinned(env, ready)
    try:
        rejected(bound, b"agent recovery_required", 125)
        invoke(bound, "status", stdout=ready)
        invoke(bound, "ping", stdout=b"pong\n")
        require(b"sync=confirmed" in invoke(bound, "stop")[0], "recovery instance stop")
        passed(report, "recovery_blocks_console_and_preserves_running_agent")
    finally:
        force_cleanup(bound)


def exercise(env, scratch, output, report):
    instance = scratch / "console instance"
    env = dict(env, XEW_INSTANCE=str(instance), XEW_TRACE="0")
    rejected(env, b"no resident session")
    require(not instance.exists(), "attach provisioned an absent instance")
    ready = invoke(env, "start", timeout=35)[0]
    bound = pinned(env, ready)
    data = report["console"] = {"generation": bound["XEW_GENERATION"], "sessions": []}
    sessions = data["sessions"]
    detached = ready.replace(b"activity=idle", b"activity=detached")
    attached = ready.replace(b"activity=idle", b"activity=console")
    try:
        rejected(dict(bound, XEW_GENERATION="stale"), b"stale generation")
        invoke(bound, "pause")
        rejected(bound, b"invalid_state paused")
        invoke(bound, "resume", stdout=ready)
        invoke(bound, "exec", "hello", stdout=hello)
        source = scratch / "console source"
        source.write_bytes(b"message from macOS\n")
        invoke(bound, "import", source, "readme.txt")
        with terminal(bound, output, sessions, "attach_first") as shell:
            shell.expect(b"xsh> ")
            require(shell.output.count(b"Welcome to Xshell") == 1 and b"event=kernel_enter" not in shell.output,
                    "expected one fresh Xsh greeting")
            ps = shell.command("ps", b"name=files ", b"name=supervisor ", b"name=xew_agent ", b"name=console ")
            require(re.findall(rb"pid=(\d+) name=", ps) == [b"1", b"2", b"3", b"4"], "unexpected boot population")
            baseline = shell.command("stats", b"tasks=4 completions=0")
            data["free_before"] = int(re.search(rb"free=(\d+)", baseline)[1])
            shell.command("kill 2", b"kill: invalid pid")
            shell.command("exec demo XEW", b"arg[1]=XEW", b"program exited with status 42")
            invoke(bound, "status", stdout=attached)
            rejected(bound, b"busy console attached")
            for args in (("pause",), ("stop",), ("exec", "hello")):
                invoke(bound, *args, rc=1, stdout=b"", error=b"busy console attached")
            shell.send("cat /xew/re", b"cat /xew/re")
        invoke(bound, "status", stdout=detached)
        invoke(bound, "exec", "hello", stdout=hello)
        invoke(bound, "status", stdout=ready)
        with terminal(bound, output, sessions, "attach_line", bare=True) as shell:
            shell.expect(b"xsh> cat /xew/re\x1b[K")
            shell.command("adme.txt", b"message from macOS")
            shell.send(b"\x1b[A", b"xsh> cat /xew/readme.txt")
            shell.command("", b"message from macOS")
            require(b"Welcome to Xshell" not in shell.output, "Xsh restarted during handoff")
            shell.send("edit /xew/draft.txt\r", b"(new)", b"| ")
            shell.send("first line\r", b"first line", b"| ")
            shell.send("来自 Xsh", "来自 Xsh".encode())
        invoke(bound, "status", stdout=detached)
        passed(report, "attach_exclusive_tty_partial_line_history_and_same_generation")
        fresh = scratch / "unsaved"
        for args in (("stop",), ("exec", "hello"), ("exec", "-i", "cat"), ("export", "draft.txt", fresh),
                     ("import", source, "draft.txt")):
            invoke(bound, *args, rc=1, stdout=b"", error=b"busy")
        require(not fresh.exists(), "busy export published an output")
        invoke(bound, "ping", stdout=b"pong\n")
        with terminal(bound, output, sessions, "attach_edit", end="term") as shell:
            shell.expect("| 来自 Xsh\x1b[K".encode())
            shell.send(" 的文字\r", b"| ")
            shell.send(":r 1\r", b"text| ")
            shell.send("new first", b"new first")
        invoke(bound, "status", stdout=detached)
        invoke(bound, "stop", rc=1, error=b"busy")
        with terminal(bound, output, sessions, "attach_replace") as shell:
            shell.expect(b"text| new first\x1b[K")
            shell.send(" line\r", b"| ")
            shell.send(":p\r", b"new first line", "来自 Xsh 的文字".encode(), b"| ")
            shell.command(":wq", b"[edit] saved /xew/draft.txt")
        expected = "new first line\n来自 Xsh 的文字\n".encode()
        invoke(bound, "export", "draft.txt", fresh)
        require(fresh.read_bytes() == expected, "editor lost data at handoff")
        data["saved_sha256"] = sha256(fresh)
        passed(report, "editor_utf8_draft_reconnect_busy_stop_and_signal_restore")
        with terminal(bound, output, sessions, "attach_foreground") as shell:
            shell.expect(b"xsh> ")
            shell.send("exec spin\r", b"[spin] alive")
        invoke(bound, "stop", rc=1, error=b"busy")
        invoke(bound, "status", stdout=detached)
        with terminal(bound, output, sessions, "attach_cancel") as shell:
            shell.send(b"\x1b", b"program cancelled (code=-27)", b"xsh> ")
            child = shell.command("spawn spin", b"[loader] started pid=")
            pid = re.search(rb"started pid=(\d+)", child)[1].decode()
            shell.command("ps", f"pid={pid} name=spin ".encode())
        invoke(bound, "stop", rc=1, error=b"busy")
        with terminal(bound, output, sessions, "attach_kill") as shell:
            shell.expect(b"xsh> ")
            shell.command("kill " + pid, b"kill: accepted")
            shell.command("stats", b"tasks=4 completions=1")
        invoke(bound, "stop", rc=1, error=b"busy")
        with terminal(bound, output, sessions, "attach_wait") as shell:
            shell.expect(b"xsh> ")
            shell.command("wait " + pid, b"program cancelled (code=-9)")
            stats = shell.command("stats", b"tasks=4 completions=0")
            data["free_after"] = int(re.search(rb"free=(\d+)", stats)[1])
            require(data["free_after"] == data["free_before"], "attach cycle leaked pages")
        invoke(bound, "status", stdout=detached)
        require(b"sync=confirmed" in invoke(bound, "stop")[0], "Xsh stop not confirmed")
        data["exit"] = exit_check(bound, "resident", "agent_stop", "confirmed", 0)
        cold = scratch / "read after Xsh"
        invoke(env, "export", "draft.txt", cold)
        require(cold.read_bytes() == expected, "cold Xsh readback")
        data["cold_sha256"] = sha256(cold)
        passed(report, "foreground_escape_background_wait_sync_and_cold_readback")
    finally:
        force_cleanup(bound)
    new = pinned(env, invoke(env, "start", timeout=35)[0])
    try:
        rejected(bound, b"stale generation")
        with terminal(new, output, sessions, "attach_force", end="forced") as shell:
            shell.expect(b"xsh> ")
            require(b"sync=unconfirmed" in invoke(new, "stop", "--force")[0], "force did not interrupt terminal")
        data["forced_exit"] = exit_check(new, "resident", "forced_stop", "unconfirmed", 143)
        invoke(env, "exec", "hello", stdout=hello)
        passed(report, "console_force_disconnect_restore_and_reopen")
    finally:
        force_cleanup(new)
