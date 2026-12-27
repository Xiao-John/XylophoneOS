#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Xsh, native process/VM/thread APIs and a real virtio-blk disk on virt."""

import argparse
from contextlib import contextmanager
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import f22_demand_zero_guest as demand
from aarch64_boot_smoke import bind_native, sha256
from aarch64_cxx import verify as verify_sdk
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from run_aarch64 import ESP_NAME, qemu_command
from shell_launch_support import check_result, write_report
from task_smoke import send_bytes
from work_disk import transfer

PROBES = {"native": ROOT / "tests/fixtures/aarch64/sdk_probe.cpp",
          "indirect": ROOT / "tests/fixtures/aarch64/indirect_preemption.cpp",
          "layout": ROOT / "tests/fixtures/aarch64/tls_layout.cpp", "demand": demand.SOURCE}
SDK_MARKERS = (
    b"ARM_DEVICE_PASS bootstrap=denied block=denied",
    b"ARM_VM_PASS wx=denied rx=42,43 demand=zero reclaim=stable",
    b"ARM_THREADS_PASS tls=isolated wait=woken timeout=expired join=64bit",
    b"ARM_SDK_PASS files=sync", b"ARM_SDK_FINI",
)
PROOF = b"hello from native AArch64\n"
RTC = "base=2024-01-01T00:00:00,clock=vm"
RTC_EPOCH = 1704067200


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def xsh(guest, line, *markers, timeout=25):
    data = command(guest, line, b"xsh> ", timeout=timeout)
    for marker in markers:
        require(marker in data, f"{line}: missing {marker!r}: {data[-1000:]!r}")
    return data


def check(guest, report, name, exercise):
    row = {"name": name, "status": "failed", "before": resources(guest)}
    report["checks"].append(row)
    exercise(row)
    row["after"] = resources(guest)
    require(row["before"] == row["after"], f"{name}: resource leak {row}")
    row["status"] = "passed"
    print(f"[aarch64] {name} PASS", flush=True)


@contextmanager
def session(build, output, report, name, disk, *, usable):
    manifest = bind_native(build)
    image = build / ESP_NAME
    cmd = [*qemu_command(image, disk), "-rtc", RTC]
    firmware = Path(cmd[cmd.index("-bios") + 1])
    row = {"name": name, "status": "failed", "build_id": manifest["build_id"],
           "profile": "trusted-files" if manifest["trusted_virtio"] else "denied",
           "disk": disk is not None, "esp": sha256(image), "firmware": sha256(firmware), "rtc": RTC,
           "machine": cmd[cmd.index("-machine") + 1], "cpu": cmd[cmd.index("-cpu") + 1],
           "cpus": int(cmd[cmd.index("-smp") + 1]), "memory": cmd[cmd.index("-m") + 1],
           "qemu": subprocess.check_output([cmd[0], "--version"], text=True).splitlines()[0],
           "qemu_sha256": sha256(Path(cmd[0])), "serial": name + "_serial.log"}
    report["boots"].append(row)
    guest = Guest(image, name, log_dir=output, qmp_enabled=False, serial_command=cmd)
    try:
        guest.expect_supervisor(timeout=45)
        for marker in (f"arch=aarch64 build={row['build_id']}",
                       f"pci=ecam functions={2 if disk else 1} dma={row['profile']}",
                       "[virt] gic=v2 timer=cntv ppi=27 tick_ns=10000000",
                       "[virt] pl011 owner=el0", "AArch64 native"):
            require(marker.encode() in guest.output, f"{name}: missing {marker}")
        require((b"maintenance: persistent recovery required" in guest.output) != usable,
                f"{name}: unexpected Files recovery gate")
        yield guest
        for marker in (b"[panic]", b"[boot] result=failed", b"BOOT_ERROR:", b"ARM_SDK_FAIL",
                       b"event=invalid_user_return", b"F22_DEMAND_FAIL", b"[primitive] FAILED",
                       b"unavailable=rtc_invalid"):
            require(marker not in guest.output, f"{name}: unexpected {marker}")
        require(guest.process.poll() is None, f"{name}: guest stopped")
        row["status"] = "passed"
    finally:
        guest.close()
        row["serial_sha256"] = sha256(output / row["serial"])
    print(f"[virt] {name} PASS", flush=True)


def check_preemption(guest, report):
    for marker in (b"el0 context=tls+simd+gpr pass fpcr+fpsr=preserved", b"el0 ipc=length+pointer rejected",
                   b"el0 ipc=ping", b"el0 exit=clean",
                   b"pid=5 vector=14 elr=0x0000000040000008 far=0xffff000042000000 result=killed"):
        guest.expect(marker)
    # The supervisor can disable lifecycle tracing before the faulting
    # probe is reaped. Check both the live identities and task_total,
    # which is decremented only after destroy_task releases the slot.
    counts = []
    for _ in range(5):
        listing = xsh(guest, "ps", b"name=files ", b"name=supervisor ", b"name=console ")
        match = re.search(rb"pid=2 name=spinner state=\w ticks=(\d+)", listing)
        require(match, "missing the non-yielding spinner")
        counts.append(int(match[1]))
        live = sorted(int(pid) for pid in re.findall(rb"(?m)^pid=(\d+) name=", listing))
        snapshot = resources(guest)
        if counts[-1] > counts[0] and live == [2, 7, 8, 9] and snapshot[1:] == (4, 0):
            break
    require(counts[-1] > counts[0], "the non-yielding spinner did not accrue timer ticks")
    require(live == [2, 7, 8, 9] and snapshot[1:] == (4, 0),
            f"boot tasks not reclaimed: live={live}, resources={snapshot}")
    report["checks"].append({"name": "el0_preemption_ipc_context_and_isolation",
                             "spinner_ticks": counts, "live_pids": live, "resources": snapshot,
                             "probe_reclaim_trace": b"event=reclaimed pid=5 pages=" in guest.output,
                             "status": "passed"})


def prepare(guest):
    xsh(guest, "demo quiet", b"demo tasks stopped")
    xsh(guest, "trace on", b"xsh: trace on")
    baseline = resources(guest)
    require(baseline[1:] == (3, 0), f"unexpected service population {baseline}")
    return baseline


def processes(guest, row):
    xsh(guest, "elftest", b"result=pass resources=stable")
    xsh(guest, "primtest", b"page_pressure=65536 ", b"checked rollback=stable", timeout=90)
    xsh(guest, "filetest", b"[filetest] result=pass")
    check_result(xsh(guest, "exec demo hello world"), 42,
                 (b"[demo] bss=zero data=valid argc=3", b"arg[1]=hello", b"arg[2]=world",
                  b"[demo] handles=checked create=denied"))
    check_result(xsh(guest, "exec slow", b"event=wait_blocked parent=7"), -7)
    check_result(xsh(guest, "exec ipc_probe"), 0, (b"IPC_ENDPOINT_PASS",))
    check_result(xsh(guest, "exec-file hello.elf"), 0, (b"hello from file",))
    for target, reason in (("bad_magic", "header"), ("bad_interp", "unsupported"),
                           ("bad_overflow", "bounds"), ("wrong_isa", "target")):
        data = xsh(guest, "exec " + target, ("elf: rejected reason=" + reason).encode(), b"exec: error=-2")
        require(b"started pid=" not in data, f"unexpected start for {target}")
    for mode in ("", " readonly", " nx"):
        data = xsh(guest, "exec fault" + mode, b"kind=faulted code=0 vector=14", b"event=reclaimed")
        child = re.search(rb"\[loader\] started pid=(\d+)", data)
        require(child and b"[wait] pid=" + child[1] + b" kind=faulted" in data,
                "fault delivered to the wrong process")
    spin = xsh(guest, "spawn spin", b"[loader] started pid=")
    pid = re.search(rb"\[loader\] started pid=(\d+)", spin)[1].decode()
    xsh(guest, "ps", f"pid={pid} name=spin ".encode())
    xsh(guest, "kill " + pid, b"kill: accepted")
    xsh(guest, "wait " + pid, f"[wait] pid={pid} kind=killed code=-9".encode())
    xsh(guest, "wait " + pid, b"wait: error=-1")
    start = len(guest.output)
    send_bytes(guest, b"exec spin\r")
    guest.expect(b"[spin] alive", start=start)
    guest.expect(b"event=wait_blocked", start=start)
    send_bytes(guest, b"\x1b")
    for marker in (b"event=cancelled_by_escape", b"kind=killed code=-27", b"xsh> "):
        guest.expect(marker, start=start)
    row.update(elf_rejections=4, isolated_faults=3, pressure_pages=65536,
               killed_pid=int(pid), foreground_cancelled=True)


def storage(guest):
    data = xsh(guest, "files-resources", b"mounted=1 recovery_failed=0",
               b"backend=virtio ", b"ready=1 failed=0 readonly=0", b"in_flight=0", b"failures=0")
    flush = re.search(rb"\[storage-flush\] submitted=(\d+) succeeded=(\d+)", data)
    require(flush and int(flush[1]) > 0 and flush[1] == flush[2], "virtio flush did not complete")
    return int(flush[1])


def probe(guest, row, *, host_start_ns=None):
    mode = "virt" if host_start_ns is None else "apple_vz"
    data = xsh(guest, "exec-file /arm/native.elf " + mode)
    check_result(data, 0, SDK_MARKERS)
    match = re.search(rb"ARM_CLOCK_PASS realtime_ns=(\d+)", data)
    require(match, "missing wall clock sample")
    row["realtime_ns"] = int(match[1])
    if host_start_ns is None:
        require(RTC_EPOCH <= row["realtime_ns"] // 1_000_000_000 < RTC_EPOCH + 300,
                "PL031 did not supply the configured UTC epoch")
    else:
        # EFI supplies whole seconds. Compare only to this actual boot interval.
        row.update(host_start_ns=host_start_ns, host_end_ns=time.time_ns())
        require(host_start_ns - 1_000_000_000 <= row["realtime_ns"] <= row["host_end_ns"] + 1_000_000_000,
                "EFI UTC did not match the host clock")
    require(data.count(b"ARM_SDK_FINI") == 1, "unexpected CRT cleanup count")
    xsh(guest, "cat /arm/proof.txt", PROOF)
    xsh(guest, "sync", b"[files] sync=ok")
    row["flushes"] = storage(guest)


def compile_probes(build, scratch, output, report, *, probes=PROBES):
    # Only the copied SDK and the application source are present in the build directory.
    sdk = scratch / "relocated_sdk"
    shutil.copytree(build / "sdk", sdk)
    require(verify_sdk(sdk)["build_id"] == report["system"]["build_id"], "SDK mismatch")
    for name, source in probes.items():
        local = scratch / source.name
        shutil.copyfile(source, local)
        program = output / (name + ".elf")
        subprocess.run([sys.executable, sdk / "xos_cxx.py", local, "-o", program],
                       cwd=scratch, check=True, timeout=90)
        require(sha256(source) == sha256(local), "probe source changed")
        report["programs"][name] = {"source": sha256(local), "elf": sha256(program)}
    require(sha256(sdk / "manifest.json") == report["system"]["sdk"], "SDK changed during build")
    verify_sdk(sdk)


def bind(build):
    manifest = bind_native(build)
    return {"build_id": manifest["build_id"], "trusted": manifest["trusted_virtio"],
            "manifest": sha256(build / "manifest.json"), "sdk": sha256(build / "sdk/manifest.json"),
            "kernel": sha256(build / "kernel.elf"), "efi": sha256(build / "BOOTAA64.EFI")}


def install_checks(guest, report):
    check_preemption(guest, report)
    prepare(guest)
    check(guest, report, "process_loader_wait_faults_and_reap", lambda row: processes(guest, row))
    for name in ("arm", "bin"):
        xsh(guest, "mkdir /" + name, b"[files] directory created")
    xsh(guest, "ls", b"arm/", b"bin/")
    xsh(guest, "sync", b"[files] sync=ok")
    report["initial_flushes"] = storage(guest)


def install_programs(disk, output, scratch):
    transfer(disk, "import", "/arm/native.elf", output / "native.elf")
    transfer(disk, "import", "/arm/indirect.elf", output / "indirect.elf")
    transfer(disk, "import", "/arm/layout.elf", output / "layout.elf")
    transfer(disk, "import", demand.PROGRAM, output / "demand.elf")
    malformed = bytearray((output / "native.elf").read_bytes())
    malformed[24] |= 1
    (scratch / "unaligned.elf").write_bytes(malformed)
    transfer(disk, "import", "/arm/unaligned.elf", scratch / "unaligned.elf")
    bad = bytearray((output / "native.elf").read_bytes())
    struct.pack_into("<H", bad, 18, 62)
    (scratch / "pc.elf").write_bytes(bad)
    transfer(disk, "import", "/arm/pc.elf", scratch / "pc.elf")


def execute_checks(guest, report, *, host_start_ns=None):
    prepare(guest)
    rejected = xsh(guest, "exec-file /arm/pc.elf", b"elf: rejected reason=target")
    require(b"started pid=" not in rejected, "foreign ELF started")
    rejected = xsh(guest, "exec-file /arm/unaligned.elf", b"elf: rejected reason=entry")
    require(b"started pid=" not in rejected, "misaligned ELF started")
    check(guest, report, "reject_unassigned_svc", lambda row: xsh(
        guest, "exec-file /arm/native.elf bad_svc", b"ARM_SVC_NEGATIVE",
        b"kind=faulted code=0 vector=13", b"event=reclaimed"))
    check(guest, report, "relocated_sdk", lambda row: probe(guest, row, host_start_ns=host_start_ns))
    check(guest, report, "indirect_branch_preemption",
          lambda row: check_result(xsh(guest, "exec-file /arm/indirect.elf"), 0,
                                   (b"ARM_INDIRECT_PASS blr=ok br=ok ticks>=64",)))
    check(guest, report, "mixed_tls_alignment_and_worker_reuse",
          lambda row: check_result(xsh(guest, "exec-file /arm/layout.elf"), 0,
                                   (b"ARM_TLS_LAYOUT_PASS tdata=8 tbss=64 reuse=3",)))
    for case in demand.CASES:
        row = {"name": "demand_zero_" + case[0]}
        report["checks"].append(row)
        demand.run_case(guest, case, row)
        print(f"[aarch64] {row['name']} PASS", flush=True)
    xsh(guest, "sync", b"[files] sync=ok")


def restart_checks(guest, report, *, host_start_ns=None):
    prepare(guest)
    xsh(guest, "ls /arm", b"proof.txt size=26 ", b"native.elf size=")
    xsh(guest, "cat /arm/proof.txt", PROOF)
    check(guest, report, "cold_restart_and_relaunch", lambda row: probe(guest, row, host_start_ns=host_start_ns))


def run(build, denied, output, report):
    report.update(system=bind(build), disabled=bind(denied), runner=sha256(Path(__file__)))
    require(report["system"]["trusted"] and not report["disabled"]["trusted"], "wrong storage profiles")
    with tempfile.TemporaryDirectory(dir=output) as temporary:
        scratch = Path(temporary)
        compile_probes(build, scratch, output, report)
        disk = scratch / "work.img"
        create_fat32(disk, 512)
        before = sha256(disk)
        for system, name, attached in ((denied, "denied", disk), (build, "absent", None)):
            with session(system, output, report, name, attached, usable=False) as guest:
                xsh(guest, "ls", b"[files] list error=-7")
                xsh(guest, "mkdir /blocked", b"command blocked")
                xsh(guest, "sync", b"command blocked")
                xsh(guest, "ps", b"name=supervisor ", b"name=files ")
        require(sha256(disk) == before, "ungranted device was modified")
        report["ungranted_disk_sha256"] = before
        with session(build, output, report, "install", disk, usable=True) as guest:
            install_checks(guest, report)
        install_programs(disk, output, scratch)
        with session(build, output, report, "execute", disk, usable=True) as guest:
            execute_checks(guest, report)
        transfer(disk, "export", "/arm/proof.txt", scratch / "proof.txt")
        require((scratch / "proof.txt").read_bytes() == PROOF, "unexpected on-disk proof")
        report["disk_after_sync"] = sha256(disk)
        with session(build, output, report, "restart", disk, usable=True) as guest:
            restart_checks(guest, report)
    require(bind(build) == report["system"] and bind(denied) == report["disabled"], "input changed")
    require(sha256(Path(__file__)) == report["runner"], "runner changed")
    for name, source in PROBES.items():
        require(report["programs"][name] == {"source": sha256(source), "elf": sha256(output / (name + ".elf"))},
                "program changed during guest checks")
    report["status"] = "passed"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", type=Path, required=True, help="--trusted-virtio build")
    parser.add_argument("--denied", type=Path, required=True, help="default build with DMA disabled")
    parser.add_argument("--output", type=Path, help="fresh directory for logs and report")
    args = parser.parse_args()
    output = (args.output.resolve() if args.output else
              Path(tempfile.mkdtemp(prefix="native_checks_", dir=args.system.resolve())))
    print(f"[virt] receipts: {output}", flush=True)
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        parser.error("use a fresh output directory")
    report = {"status": "failed", "checks": [], "boots": [], "programs": {}}
    try:
        run(args.system.resolve(), args.denied.resolve(), output, report)
    except (Exception, KeyboardInterrupt) as error:
        report["error"] = str(error)
        raise
    finally:
        write_report(output / "report.json", report)


if __name__ == "__main__":
    main()
