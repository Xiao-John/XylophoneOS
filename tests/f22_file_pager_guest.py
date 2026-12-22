#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify split-process native file paging through actual CPU faults."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from boot_smoke import Guest
from f20_files_resource_observation_guest import operator_sample
from f20_ipc_resource_guest import snapshot as ipc_snapshot
from make_work_disk import make_image
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, sha, write_report
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


MODES = ("basic", "cold_unmap", "warm_death", "write", "execute", "timeout", "kill_client", "kill_pager")
FIXTURES = ROOT / "tests/fixtures/vm2"
SOURCES = (FIXTURES / "file_pager_client.cpp", FIXTURES / "file_pager_service.cpp",
           FIXTURES / "file_pager_fixture.hpp", Path(__file__).resolve())
CLIENT = "/bin/file_pager_client.elf"
SERVICE = "/bin/file_pager_service.elf"
ADDRESS = 0x100050000000
PAGE = 4096


def require(value, message):
    if not value:
        raise AssertionError(message)


def compile_probe(system, output, source):
    sdk = system / "sdk"
    compiler = tool("g++")
    obj = output / (source.stem + ".o")
    elf = output / (source.stem + ".elf")
    with (output / (source.stem + "_compile.log")).open("w") as log:
        subprocess.run(
            [compiler, *COMMON_FLAGS, *X86_FLAGS, "-I", str(sdk / "include"), "-c", str(source), "-o", str(obj)],
            check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run(
            [compiler, *X86_FLAGS, "-nostdlib", "-static", "-no-pie",
             "-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096",
             "-T", str(sdk / "user.ld"), str(sdk / "crt0.o"), str(obj), str(sdk / "lib/libxos.a"), "-o", str(elf)],
            check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    return elf


def marker_rows(output, name):
    # Guest receipts can follow a partial Xsh command echo on the same line.
    pattern = re.escape(name.encode()) + rb" (\d+) (\d+)\r?$"
    return [tuple(map(int, match)) for match in re.findall(pattern, output, re.M)]


def receipt_from(guest, name, start):
    marker = name.encode() + b" "
    guest.expect(marker, start=start, timeout=15)
    guest.expect(b"\n", start=guest.output.index(marker, start), timeout=5)
    rows = marker_rows(bytes(guest.output[start:]), name)
    require(len(rows) == 1, f"missing or repeated {name} in {bytes(guest.output[start:])[-3000:]!r}")
    return rows[0]


def spawn(guest, program, arguments):
    output = command(guest, "spawn-file " + program + " " + " ".join(arguments), b"xsh> ", timeout=30)
    children = re.findall(rb"\[loader\] started pid=(\d+)", output)
    require(len(children) == 1, f"missing loader PID: {output[-2500:]!r}")
    return int(children[0])


def wait_for(guest, pid, kind, fault_address=ADDRESS):
    output = command(guest, f"wait {pid}", b"xsh> ", timeout=25)
    pattern = fr"\[wait\] pid={pid} kind={kind} code=(-?\d+)".encode()
    if kind == "faulted":
        pattern += fr" vector=14 address={fault_address}".encode()
    matches = re.findall(pattern + rb"\r?\n", output)
    require(len(matches) == 1 and (kind != "exited" or matches[0] == b"0"),
            f"PID {pid}: missing {kind} result: {output[-2500:]!r}")
    return int(matches[0])


def create_gate(guest, path):
    command(guest, f"mkdir {path}", b"[files] directory created")


def sample(guest):
    guest_resources = resources(guest)
    ipc = ipc_snapshot(guest)
    files = operator_sample(guest)
    file_fields = ("used", "limits", "closing", "pinned", "mounted", "recovery_failed")
    return {"guest": guest_resources, "ipc": ipc["pools"], "ipc_details": ipc["details"],
            "files": {field: files[field] for field in file_fields}}


def assert_reclaimed(guest, baseline):
    for _ in range(10):
        observed = sample(guest)
        if observed == baseline:
            return observed
        pump(guest, 0.1)
    raise AssertionError(f"pager case resource drift: {baseline!r} -> {observed!r}")


def run_case(guest, mode, paths, receipt):
    origin, replacement, moved, go, release, after, valid = paths
    receipt.update(mode=mode, status="failed")
    before = sample(guest)
    receipt["before"] = before
    start = len(guest.output)
    service = spawn(guest, SERVICE, [mode, origin, release, moved, valid])
    reported, endpoint = receipt_from(guest, "F22_PAGER_SERVICE_READY", start)
    require(reported == service and endpoint > 0, "wrong pager endpoint owner")
    client = spawn(guest, CLIENT, [mode, str(service), str(endpoint), go, moved, after])
    reported, owned = receipt_from(guest, "F22_PAGER_CLIENT_MAPPED", start)
    require(reported == client and owned > 0, "wrong mapping owner")
    require(receipt_from(guest, "F22_PAGER_RECEIVING", start) == (service, client),
            "control channel peer does not match the fault client")
    receipt.update(service_pid=service, client_pid=client, process_owned_before=owned)

    if mode == "basic":
        command(guest, f"mv {origin} {moved}", b"[files] renamed")
        command(guest, f"mv {replacement} {origin}", b"[files] renamed")
        bound = sample(guest)
        receipt["bound_before_fault"] = bound
        require(bound["files"]["pinned"] == before["files"]["pinned"] + 1 and
                bound["ipc"][-2] == before["ipc"][-2],
                "mapping before CPU access must retain its file with zero fault calls")
    create_gate(guest, go)

    pending_modes = ("basic", "timeout", "kill_client", "kill_pager", "warm_death")
    if mode in pending_modes:
        index, deadline = receipt_from(guest, "F22_PAGER_PENDING", start)
        require(index == 0 and deadline > 0, "wrong initial page fault")
        if mode == "basic":
            waiting = sample(guest)
            receipt["waiting_for_pager"] = waiting
            require(waiting["ipc"][-2] == before["ipc"][-2] + 1 and
                    waiting["ipc_details"][1] == before["ipc_details"][1] + 1,
                    "first CPU fault did not occupy one delivered call")
            create_gate(guest, release)
            require(receipt_from(guest, "F22_PAGER_BAD_SOURCE", start) == (0, 1),
                    "provider did not reject the cold source page")
            rejected = sample(guest)
            require(rejected == waiting, "bad source changed physical or IPC resources")
            receipt["after_bad_source"] = rejected
            create_gate(guest, valid)
        elif mode == "kill_client":
            command(guest, f"kill {client}", b"kill: accepted")
        elif mode == "kill_pager":
            command(guest, f"kill {service}", b"kill: accepted")
        elif mode == "warm_death":
            create_gate(guest, release)
            require(receipt_from(guest, "F22_PAGER_WARM", start) == (client, 1),
                    "client did not verify the first resident page")
            command(guest, f"kill {service}", b"kill: accepted")

    client_outcome = "exited" if mode in ("basic", "cold_unmap") else "killed" if mode == "kill_client" else "faulted"
    service_outcome = "killed" if mode in ("kill_pager", "warm_death") else "exited"
    if mode in ("cold_unmap", "warm_death"):
        if mode == "cold_unmap":
            require(receipt_from(guest, "F22_PAGER_COLD_UNMAP", start) == (client, 0) and
                    receipt_from(guest, "F22_PAGER_CLOSED", start) == (service, 1),
                    "cold unmap did not publish endpoint close")
        receipt["service_exit"] = {"kind": service_outcome, "code": wait_for(guest, service, service_outcome)}
        # The client remains alive behind its second gate while the pin and
        # endpoint disappear. Allow the Files service to observe a killed peer.
        for _ in range(10):
            after_provider = sample(guest)
            if (after_provider["files"]["pinned"] == before["files"]["pinned"] and
                    after_provider["ipc"] == before["ipc"] and
                    after_provider["guest"][1] == before["guest"][1] + 1):
                break
            pump(guest, 0.1)
        else:
            raise AssertionError("pager endpoint or pin remained after provider exit")
        receipt["after_provider"] = after_provider
        create_gate(guest, after)
    fault_address = ADDRESS + 2 * PAGE if mode == "warm_death" else ADDRESS
    receipt["client_exit"] = {"kind": client_outcome, "code": wait_for(guest, client, client_outcome, fault_address)}
    if mode in ("timeout", "kill_client"):
        create_gate(guest, release)
    if "service_exit" not in receipt:
        receipt["service_exit"] = {"kind": service_outcome, "code": wait_for(guest, service, service_outcome)}

    output = bytes(guest.output[start:])
    require(b"F22_PAGER_FAIL" not in output, f"fixture failed: {output[-3000:]!r}")
    pending = marker_rows(output, "F22_PAGER_PENDING")
    expected_pending = [0, 2] if mode == "basic" else [0] if mode in pending_modes else []
    require([index for index, _ in pending] == expected_pending, "unexpected fault delivery sequence")
    supplied = marker_rows(output, "F22_PAGER_SUPPLIED")
    expected_supplied = {"basic": [(0, PAGE), (2, 37)], "warm_death": [(0, PAGE)]}
    require(supplied == expected_supplied.get(mode, []), "unexpected page supply")
    stale = marker_rows(output, "F22_PAGER_STALE")
    require(stale == ([(0, 1)] if mode in ("timeout", "kill_client") else []), "unexpected late supply result")
    if mode == "basic":
        require(marker_rows(output, "F22_PAGER_CLIENT_RESIDENCY") == [(1, 2)] and
                marker_rows(output, "F22_PAGER_CLIENT_DONE") == [(client, 2)],
                "missing native residency, data or release receipt")
    elif mode == "cold_unmap":
        require(marker_rows(output, "F22_PAGER_CLIENT_DONE") == [(client, 0)], "missing cold-unmap receipt")
    elif mode == "warm_death":
        require(marker_rows(output, "F22_PAGER_WARM_SURVIVED") == [(client, 1)],
                "resident page changed after provider death")
    elif mode in ("write", "execute"):
        marker = f"F22_PAGER_DENIED_{mode.upper()}".encode()
        require(re.search(marker + rb"\r?$", output, re.M),
                "permission fault reached an unexpected instruction")
    if service_outcome == "exited":
        require(marker_rows(output, "F22_PAGER_SERVICE_DONE") == [(service, len(expected_pending))],
                "missing pager shutdown and pin release receipt")
    receipt.update(pending_pages=expected_pending, supplied_bytes=[size for _, size in supplied],
                   rejected_late_supplies=len(stale), after=assert_reclaimed(guest, before), status="passed")


def run_guest(system, output, binaries, modes, report):
    with tempfile.TemporaryDirectory(prefix="xos_file_pager_") as temporary:
        folder = Path(temporary)
        disk = folder / "work.img"
        disk.write_bytes(make_image())
        transfer(disk, "mkdir", "/bin")
        transfer(disk, "import", CLIENT, binaries[0])
        transfer(disk, "import", SERVICE, binaries[1])
        paths = []
        data = bytes((((index * 37) ^ (index // 31)) + 9) & 255 for index in range(2 * PAGE + 37))
        seed, replacement = folder / "source.bin", folder / "replacement.bin"
        seed.write_bytes(data)
        replacement.write_bytes(b"new path content")
        report["inputs"]["file_sha256"] = hashlib.sha256(data).hexdigest()
        for index in range(len(modes)):
            origin, substitute, moved = (f"/p{index}{letter}.bin" for letter in ("a", "b", "m"))
            transfer(disk, "import", origin, seed)
            transfer(disk, "import", substitute, replacement)
            paths.append((origin, substitute, moved, f"/p{index}go", f"/p{index}send",
                          f"/p{index}after", f"/p{index}valid"))

        guest = Guest(system / "xos-install.iso", "f22_file_pager", work_disk=disk, iso=True,
                      log_dir=output, qmp_enabled=False)
        try:
            report["qemu_version"] = subprocess.check_output(
                [guest.command[0], "--version"], text=True, timeout=10).splitlines()[0]
            report["qemu_command"] = [
                argument.replace(str(system), "${SYSTEM}").replace(str(disk), "${WORK_DISK}")
                for argument in ["${QEMU}", *guest.command[1:]]
            ]
            boot_guest(guest)
            command(guest, "audio stop", b"audio: service stopped")
            for mode, case_paths in zip(modes, paths, strict=True):
                receipt = {}
                report["cases"].append(receipt)
                run_case(guest, mode, case_paths, receipt)
        finally:
            guest.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=MODES, help="run only the selected case; repeatable")
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output), "output overlaps the built system")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "failed", "cases": []}
    try:
        manifest = bind_system(system)
        require(not manifest.get("vm1_probe"), "file pager gate requires the ordinary kernel")
        fixture_sources = {path.relative_to(ROOT).as_posix(): sha(path) for path in SOURCES}
        report["inputs"] = {
            "build_id": manifest["build_id"],
            "system_manifest_sha256": sha(system / "manifest.json"),
            "sdk_manifest_sha256": sha(system / "sdk/manifest.json"),
            "iso_sha256": manifest["artifacts"]["xos-install.iso"]["sha256"],
            "fixtures": fixture_sources,
        }
        binaries = [compile_probe(system, output, source) for source in SOURCES[:2]]
        report["inputs"]["binaries"] = {binary.name: sha(binary) for binary in binaries}
        run_guest(system, output, binaries, args.case or MODES, report)
        require(bind_system(system) == manifest and all(sha(ROOT / name) == digest
                for name, digest in fixture_sources.items()), "input identity changed during the run")
        report["status"] = "passed"
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)
    print("PASS F22 split-process file pager")


if __name__ == "__main__":
    main()
