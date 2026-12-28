# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Observe the live x86 dispatch call site on each permanent CPU stack."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from boot_smoke import Guest
from make_work_disk import make_image
from task_smoke import pump, send_bytes
from toolchain import tool


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stack_layout(kernel):
    # In this profile all four static cpu_record slots end with an aligned
    # stack. The private symbol and real CALL return PC come from this ELF.
    symbols = subprocess.check_output([tool("nm"), "-SC", kernel], text=True)
    locations = re.findall(r"^([\da-f]+)\s+([\da-f]+) [bB] "
                           r"xos::arch::\(anonymous namespace\)::cpus$", symbols, re.M)
    if len(locations) != 1:
        raise ValueError("missing unique CPU stack array")
    base, length = (int(number, 16) for number in locations[0])
    stride = length // 4
    if base % 16 or length % 4 or stride != 16 + 16384:
        raise ValueError("recheck CPU stack layout for this kernel")
    code = subprocess.check_output([tool("objdump"), "-d", "--no-show-raw-insn",
                                    "--disassemble=interrupt_common", kernel], text=True)
    sites = re.findall(r"\bcall\s+[\da-f]+ <interrupt_dispatch>\n\s*([\da-f]+):", code)
    if len(sites) != 1:
        raise ValueError("missing unique dispatch return address")
    return base, stride, int(sites[0], 16)


def command(guest, line, expected):
    start = len(guest.output)
    send_bytes(guest, line.encode() + b"\r")
    guest.expect_any((b"xsh> ", b"[panic] result=halt"), timeout=60, start=start)
    raw = bytes(guest.output[start:])
    # Trace can run between separate console writes. Keep raw guest evidence.
    result = re.sub(rb"\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n", b"", raw)
    result = re.sub(rb"\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n", b"", result)
    result = result.replace(b"[spin] alive\n", b"")
    if expected not in result or b"xsh> " not in result or b"[panic]" in raw:
        raise AssertionError((line, raw[-1024:]))
    return result


def resources(guest):
    output = command(guest, "stats", b"completions=")
    match = re.search(rb"\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)", output)
    if not match:
        raise AssertionError(output)
    return [int(field) for field in match.groups()]


def inspect_stacks(guest, layout, cpus, snapshot, report):
    base, stride, return_pc = layout
    guest.qmp("stop")
    try:
        guest.qmp("pmemsave", {"val": base, "size": stride * cpus, "filename": str(snapshot)})
        slots = snapshot.read_bytes()
    finally:
        guest.qmp("cont")
    if len(slots) != stride * cpus:
        raise AssertionError("short CPU stack sample")
    sample = []
    for cpu in range(cpus):
        start = cpu * stride
        if struct.unpack_from("<I", slots, start)[0] != cpu:
            raise AssertionError("unexpected QEMU CPU mapping")
        stack = slots[start + 16:start + stride]
        # The observed lowest non-zero byte is a lower bound on bytes used.
        # It is not a guard page or a proof of maximum stack use.
        if any(stack[:1024]):
            raise AssertionError(f"CPU {cpu} touched its bottom stack KiB")
        depth = len(stack.lstrip(b"\x00"))
        report["observed_stack_bytes"][cpu] = max(depth, report["observed_stack_bytes"][cpu])
        if struct.unpack_from("<Q", stack, len(stack) - 8)[0] == return_pc:
            sample.append(cpu)
    report["top_call_samples"].append(sample)
    return sample


def exercise(guest, layout, cpus, scratch, report):
    guest.expect(b"xos64> ", timeout=60)
    send_bytes(guest, b"run\r")
    guest.expect(f"[smp] event=runtime online={cpus}".encode(), timeout=60)
    guest.expect(b"xsh> ", timeout=60)
    command(guest, "trace on", b"xsh: trace on")
    command(guest, "demo quiet", b"demo tasks")
    command(guest, "audio stop", b"audio: service stopped")
    pump(guest, 0.4)
    baseline = report["baseline"] = resources(guest)
    if baseline[1:] != [2, 0]:
        raise AssertionError(("unexpected boot services", baseline))
    children = []
    for _ in range(cpus + 1):
        output = command(guest, "spawn spin", b"[loader] started pid=")
        match = re.search(rb"\[loader\] started pid=(\d+)", output)
        if not match or int(match[1]) in children:
            raise AssertionError(output)
        children.append(int(match[1]))
    report["children"] = children
    # Spin calls sys_ticks continuously. The CALL return address stays at
    # top-8 until replaced by e.g. idle entry. Sample several times to cover
    # cores that were idle on a particular snapshot.
    seen = set()
    for _ in range(12):
        pump(guest, 0.12)
        seen.update(inspect_stacks(guest, layout, cpus, scratch / "sample.bin", report))
        if len(seen) == cpus:
            break
    # A yielding process makes the scheduler exercise both the interrupted
    # thread and the per-CPU idle path before reporting its signed result.
    command(guest, "exec slow", b"kind=exited code=-7")
    command(guest, "exec fault readonly", b"kind=faulted code=0")
    for pid in children:
        command(guest, f"kill {pid}", b"kill: accepted")
        command(guest, f"wait {pid}", f"pid={pid} kind=killed code=-9".encode())
    final = report["final"] = resources(guest)
    if final != baseline or b"[panic]" in guest.output:
        raise AssertionError(("unexpected recovery", baseline, final))
    if len(seen) != cpus:
        raise AssertionError(f"dispatch return address absent from CPU stacks {sorted(set(range(cpus)) - seen)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--system", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--cpus", required=True, type=int, choices=(1, 2, 4))
    args = parser.parse_args()
    system = args.system.resolve()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = system / "xos-install.iso"
    kernel = system / "kernel.elf"
    manifest = json.loads((system / "manifest.json").read_bytes())
    hashes = {path.name: digest(path) for path in (image, kernel)}
    for name, receipt in hashes.items():
        if manifest["artifacts"][name]["sha256"] != receipt:
            raise ValueError("artifact mismatch " + name)
    layout = stack_layout(kernel)
    report = {"status": "failed", "cpus": args.cpus, "build_id": manifest["build_id"],
              "artifacts": hashes, "runner_sha256": digest(Path(__file__)),
              "return_pc": hex(layout[2]), "top_call_samples": [],
              "observed_stack_bytes": [0] * args.cpus}
    with tempfile.TemporaryDirectory(prefix="stack_", dir=output) as name:
        scratch = Path(name)
        disk = scratch / "work.img"
        disk.write_bytes(make_image())
        guest = Guest(image, "dispatch", work_disk=disk, cpus=args.cpus, log_dir=output)
        try:
            exercise(guest, layout, args.cpus, scratch, report)
            if any(digest(system / name) != receipt for name, receipt in hashes.items()):
                raise ValueError("kernel or boot media changed during test")
            report["status"] = "passed"
        except Exception as error:
            report["error"] = str(error)
            raise
        finally:
            guest.close()
            (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"PASS {args.cpus} CPU dispatch stacks | build {manifest['build_id']}")


if __name__ == "__main__":
    main()
