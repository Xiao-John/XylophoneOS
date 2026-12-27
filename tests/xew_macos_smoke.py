#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the signed XEW application on Apple Silicon against a disposable real VZ instance."""

import argparse
from contextlib import contextmanager
import fcntl
import json
import os
from pathlib import Path
import platform
import plistlib
import pty
import re
import select
import signal
import stat
import subprocess
import sys
import tempfile
import termios
import time

import aarch64_native_smoke as native
import xew_agent_checks as agent
import xew_resident_checks as resident
from aarch64_boot_smoke import bind_native, sha256
from aarch64_native_smoke import require, xsh
from build_xew import host, host_sources, host_tools, root, system
from run_aarch64 import ESP_NAME
from shell_launch_support import write_report
from work_disk import transfer

profile = "apple_vz_aarch64_v1"
esp = system / ESP_NAME
probes = dict(native.PROBES, command=agent.probe)


def binding():
    require((platform.system(), platform.machine()) == ("Darwin", "arm64"), "expected Apple Silicon")
    manifest = bind_native(system, platform="apple_vz")
    require(manifest["trusted_virtio"], "expected trusted Apple VZ profile")
    package = json.loads((system / "host.json").read_text())
    require(package["tools"] == host_tools() and package["sources"] == host_sources() and package["binary"] == sha256(host)
            and package["profile"] == profile and package["guest_manifest"] == sha256(system / "manifest.json")
            and package["template"] == sha256(system / "work_template.img"), "stale XEW package")
    subprocess.run(["codesign", "--verify", "--strict", host], check=True)
    entitlements = subprocess.check_output(["codesign", "-d", "--entitlements", "-", "--xml", host],
                                          stderr=subprocess.DEVNULL)
    require(plistlib.loads(entitlements).get("com.apple.security.virtualization") is True,
            "missing virtualization entitlement")
    tests = [Path(__file__), Path(agent.__file__), Path(resident.__file__),
             Path(native.__file__), Path(native.demand.__file__),
             *[root / "tests" / name for name in ("aarch64_boot_smoke.py", "process_smoke.py",
                                                   "task_smoke.py", "shell_launch_support.py")],
             root / "scripts/work_disk.py"]
    return {"profile": profile, "build_id": manifest["build_id"], "binary": package["binary"],
            "host_manifest": sha256(system / "host.json"), "tools": package["tools"],
            "macos": platform.mac_ver()[0], "os_build": subprocess.check_output(
                ["sw_vers", "-buildVersion"], text=True).strip(),
            "runners": {p.name: sha256(p) for p in tests},
            "sdk": sha256(system / "sdk/manifest.json"), "manifest": package["guest_manifest"],
            "esp": sha256(esp), "efi": sha256(system / "BOOTAA64.EFI"), "kernel": sha256(system / "kernel.elf"),
            "disk_template": package["template"], "virtualization_entitlement": True}


def invoke(env, *arguments, error=None):
    result = subprocess.run([host, *arguments], env=env, input=b"", capture_output=True, timeout=8)
    if error:
        require(result.returncode == 1 and error in result.stderr and not result.stdout,
                f"expected {error!r}, got {result!r}")
    else:
        require(result.returncode == 0, f"host command failed: {result!r}")
    return result


def configuration(scratch, env, report):
    directory = scratch / "incomplete"
    directory.mkdir()
    store, identity = directory / "efi.store", directory / "machine.id"
    invoke(env, "init", store, store, error=b"invalid_config")
    require(not store.exists(), "aliased init left a file")
    invoke(env, "init", directory / "missing/store", identity, error=b"disk_io")
    require(not identity.exists(), "failed init did not release identifier")
    invoke(env, "init", store, identity)
    before = (sha256(store), sha256(identity))
    invoke(env, "init", store, identity, error=b"invalid_config")
    invoke(dict(env, XEW_INSTANCE=str(directory)), "run", error=b"missing_image")
    require(not (directory / "work.img").exists(), "incomplete instance was reformatted")
    disk = scratch / "config.img"
    native.create_fat32(disk, 512)
    clean_disk = sha256(disk)
    alias, link, bad = scratch / "alias", scratch / "link", scratch / "bad"
    os.link(disk, alias)
    link.symlink_to(disk)
    bad.write_bytes(b"bad identity")
    invoke(env, "validate", esp, store, identity, disk)
    for boot, machine, work, error in (
            (esp, bad, disk, b"invalid_config"), (esp, identity, link, b"image_not_regular"),
            (esp, identity, directory, b"image_not_regular"), (disk, identity, alias, b"invalid_config"),
            (disk, identity, disk, b"invalid_config"), (esp, identity, scratch / "absent", b"missing_image")):
        invoke(env, "validate", boot, store, machine, work, error=error)
    require((sha256(store), sha256(identity)) == before and sha256(disk) == clean_disk,
            "validation or failed init changed an input")
    require(all(stat.S_IMODE(f.stat().st_mode) == 0o600 for f in (store, identity)), "identity mode")
    invoke(env, "validate", error=b"missing_image")
    require(not Path(env["XEW_INSTANCE"]).exists(), "validate created an instance")
    report["checks"].append({"name": "identity_config_aliases_and_partial_instance", "status": "passed"})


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
result = subprocess.run([sys.argv[1]])
if termios.tcgetattr(0) != original: sys.exit(99)
sys.exit(result.returncode)
"""


def controlling_terminal():
    os.setsid()
    fcntl.ioctl(0, termios.TIOCSCTTY, 0)


@contextmanager
def session(output, report, env, name, *, tty=False, executable=host, cwd=None):
    row = {"name": name, "status": "failed", "serial": name + "_serial.log", "host": name + "_host.log"}
    report["boots"].append(row)
    master, slave = pty.openpty() if tty else (None, None)
    arguments = [sys.executable, "-c", tty_shell, executable] if tty else [executable, "run"]
    start_ns = time.time_ns()
    with (output / row["host"]).open("wb") as errors:
        process = subprocess.Popen(arguments, env=env, cwd=cwd, stdin=slave if tty else subprocess.PIPE,
                                   stdout=slave if tty else subprocess.PIPE, stderr=errors,
                                   preexec_fn=controlling_terminal if tty else None)
        guest = xew_guest(process, master if tty else process.stdout.fileno())
        try:
            guest.expect(b"xsh> ", timeout=30)
            for marker in (f"arch=aarch64 build={report['system']['build_id']}", "mmu=on wx=verified",
                           "identity=off", "probe=ro_write", "probe=nx_fetch", "probe=stack_guard",
                           "[cow1-probe] page_tables=pass", "[vm] event=self_check result=pass",
                           "[apple_vz] gic=v3 timer=cntv ppi=27 tick_ns=10000000", "[boot] result=ready stage=E04",
                           "Welcome to Xshell", "AArch64 native"):
                require(marker.encode() in guest.output, f"missing {marker}")
            ids = re.search(rb"\[apple_vz\] pci=ecam esp=(\d+) work=(\d+) console=(\d+) dma=trusted", guest.output)
            require(ids and len(set(ids.groups())) == 3, "missing or aliased Apple PCI identities")
            row.update(pci_instances=[int(value) for value in ids.groups()], tty=tty)
            yield guest, start_ns
            for marker in (b"[panic]", b"[boot] result=failed", b"BOOT_ERROR:", b"ARM_SDK_FAIL",
                           b"event=invalid_user_return", b"F22_DEMAND_FAIL", b"[primitive] FAILED",
                           b"unavailable=rtc_invalid", b"maintenance: persistent recovery required", b"xew: state="):
                require(marker not in guest.output, f"{name}: unexpected {marker}")
            require(process.poll() is None, "premature host exit")
            if tty:
                flags = termios.tcgetattr(slave)
                require(not flags[3] & (termios.ICANON | termios.ECHO) and flags[6][termios.VINTR] == b"\x1d",
                        "TTY did not enter XEW mode")
                os.write(master, b"\x1d")
            else:
                process.terminate()
            row["exit"] = process.wait(timeout=10)
            require(row["exit"] == (130 if tty else 143), f"unexpected stop/terminal status: {row}")
            events = (output / row["host"]).read_bytes()
            require(re.findall(rb"state=(\w+)", events) == [b"starting", b"running", b"stopping", b"stopped"]
                    and b"reason=forced_stop sync=unconfirmed" in events, f"bad lifecycle: {events}")
            row["status"] = "passed"
        finally:
            if process.poll() is None:
                if tty:
                    os.killpg(process.pid, signal.SIGTERM)
                else:
                    process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    if tty:
                        os.killpg(process.pid, signal.SIGKILL)
                    else:
                        process.kill()
                    process.wait(timeout=5)
            if tty:
                os.close(master)
                os.close(slave)
            else:
                guest.output.extend(process.stdout.read())
                process.stdin.close()
                process.stdout.close()
            (output / row["serial"]).write_bytes(guest.output)
            row.update(serial_sha256=sha256(output / row["serial"]), host_sha256=sha256(output / row["host"]))
    print(f"[xew] {name} PASS", flush=True)


def run(output, report):
    report["system"] = binding()
    with tempfile.TemporaryDirectory(dir=output) as temporary:
        scratch = Path(temporary)
        instance = scratch / "fresh instance"
        disk, identity, store = (instance / name for name in ("work.img", "machine.id", "efi.store"))
        env = dict(os.environ, XEW_INSTANCE=str(instance), XEW_SYSTEM=str(system), XEW_TRACE="0")
        env.pop("XEW_GENERATION", None)
        configuration(scratch, env, report)
        agent.local_checks(env, scratch, report)
        native.compile_probes(system, scratch, output, report, probes=probes)
        with session(output, report, env, "terminal", tty=True) as (guest, _):
            for line, marker in ((b"demo quiet", b"demo tasks stopped"),
                                 (b"exec demo hello world", b"program exited with status 42"),
                                 (b"sync", b"[files] sync=ok")):
                start = len(guest.output)
                os.write(guest.fd, line + b"\r")
                guest.expect(b"xsh> ", start=start)
                require(marker in guest.output[start:], f"missing TTY marker {marker!r}")
            invoke(env, "run", error=b"busy")
            invoke(env, "ping", error=b"busy")
            other = scratch / "incomplete"
            for efi, work in ((store, scratch / "config.img"), (other / "efi.store", disk)):
                invoke(env, "run", esp, efi, other / "machine.id", work, error=b"guest_start_failed")
        report["checks"].append({"name": "first_run_tty_paste_busy_ctrl_bracket_and_restore", "status": "passed"})
        report["terminal_exit"] = resident.exit_check(env, "interactive", "forced_stop", "unconfirmed", 130)
        invoke(env, "validate")
        require(stat.S_IMODE(instance.stat().st_mode) == 0o700 and stat.S_IMODE(disk.stat().st_mode) == 0o600,
                "managed directory or disk permissions")
        require(disk.stat().st_size == 512 << 20, "wrong work disk size")
        owners = [item.stat().st_ino for item in (disk, identity, store)]
        report.update(machine=sha256(identity), initial_disk=sha256(disk), initial_store=sha256(store))
        with resident.idle_instance(env, scratch, report):
            agent.commands(env, scratch, output, report)
        resident.exercise(env, scratch, output, report)
        with session(output, report, env, "install") as (guest, _):
            xsh(guest, "cat /xew/proof.txt", agent.proof)
            agent.passed(report, "agent_file_read_by_interactive_xsh")
            native.install_checks(guest, report)
        native.install_programs(disk, output, scratch)
        with session(output, report, env, "execute") as (guest, start_ns):
            native.execute_checks(guest, report, host_start_ns=start_ns)
        transfer(disk, "export", "/arm/proof.txt", scratch / "proof.txt")
        require((scratch / "proof.txt").read_bytes() == native.PROOF, "on-disk proof mismatch")
        report["disk_after_sync"] = sha256(disk)
        with session(output, report, env, "restart") as (guest, start_ns):
            native.restart_checks(guest, report, host_start_ns=start_ns)
        require(owners == [item.stat().st_ino for item in (disk, identity, store)]
                and sha256(identity) == report["machine"], "managed instance replaced")
        report.update(final_disk=sha256(disk), final_store=sha256(store), disk_allocated=disk.stat().st_blocks * 512)
        require(report["disk_after_sync"] != report["initial_disk"], "no work disk changes")
    require(binding() == report["system"], "inputs changed during checks")
    for name, source in probes.items():
        require(report["programs"][name] == {"source": sha256(source), "elf": sha256(output / (name + ".elf"))},
                "program changed during guest checks")
    report["status"] = "passed"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="fresh receipt directory")
    args = parser.parse_args()
    output = args.output.resolve() if args.output else Path(tempfile.mkdtemp(prefix="checks_", dir=system))
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        parser.error("use a fresh output directory")
    print(f"[xew] receipts: {output}", flush=True)
    report = {"status": "failed", "boots": [], "checks": [], "programs": {}}
    try:
        run(output, report)
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)


if __name__ == "__main__":
    main()
