#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise native and GRUB boot selection, recovery and refusal on the same ESP."""

import argparse
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import boot_manager as bm  # noqa: E402
from make_work_disk import create_fat32  # noqa: E402


def guest(command, actions, log, forbidden=(), timeout=35):
    cursor = 0
    data = bytearray()
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as proc:
        try:
            for item in actions:
                if isinstance(item, bytes):
                    proc.stdin.write(item)
                    proc.stdin.flush()
                    continue
                if isinstance(item, float):
                    time.sleep(item)
                    continue
                marker = item.encode()
                deadline = time.monotonic() + timeout
                while marker not in data[cursor:]:
                    if time.monotonic() >= deadline or proc.poll() is not None:
                        raise RuntimeError(f"{log.name}: missing {item!r}, tail {data[-600:]!r}")
                    if select.select([proc.stdout], [], [], 0.25)[0]:
                        chunk = os.read(proc.stdout.fileno(), 16384)
                        if not chunk:
                            raise EOFError(f"unexpected guest exit in {log.name}")
                        data.extend(chunk)
                        if len(data) > 2 << 20:
                            raise ValueError("serial budget exceeded")
                cursor = data.index(marker, cursor) + len(marker)
            # Reject a path that printed a failure but nevertheless entered a kernel.
            end = time.monotonic() + 0.25
            while time.monotonic() < end and select.select([proc.stdout], [], [], 0.05)[0]:
                data.extend(os.read(proc.stdout.fileno(), 16384))
            for token in (*forbidden, "[panic]", "Unhandled Exception", "[boot] result=failed"):
                if token.encode() in data:
                    raise AssertionError(f"{log.name}: unexpected {token}")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            log.write_bytes(data)
    return bm.digest(data)


def run(inputs, output, modes, arches):
    output.mkdir(parents=True, exist_ok=True)
    cases = {}
    report = {"cases": cases, "status": "running"}
    receipt_path = output / "boot_matrix.json"
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        folder = Path(scratch)
        disk = folder / "work.img"
        create_fat32(disk, 512)
        for mode in modes:
            files, targets = bm.collect(inputs, arches, mode, "A", 3)
            package = bm.package(folder, files, targets, mode)
            for arch in arches:
                tag = bm.TAGS[arch]
                efi = "[uefi] XOS UEFI loader starting"
                ready = [f"[boot] event=kernel_enter arch={arch} build={targets[arch]['slots']['A']['build_id']}",
                         "[boot] event=runtime_checked bss=zero data=valid", "[boot] result=ready stage="]
                def boot(name, actions, forbidden=(), *, corrupt=()):
                    key = f"{mode}_{arch}_{name}"
                    image = folder / bm.IMAGE
                    if corrupt:
                        image = folder / "variant.img"
                        blob = bytearray((folder / bm.IMAGE).read_bytes())
                        for part in corrupt:
                            blob[package["files"][part]["offset"]] ^= 1
                        image.write_bytes(blob)
                    command = (bm.run_aarch64.qemu_command(image) if arch == "aarch64" else
                               bm.run_qemu.qemu_command(image, uefi=True, work_disk=disk))
                    log = output / f"{key}.log"
                    cases[key] = {"status": "failed", "image": bm.digest(image.read_bytes()),
                                  "qemu": subprocess.check_output([command[0], "--version"], text=True).splitlines()[0],
                                  "log": log.name}
                    try:
                        cases[key]["serial"] = guest(command, actions, log, forbidden)
                        cases[key]["status"] = "passed"
                        print(f"[bootmgr] {key} PASS", flush=True)
                    finally:
                        receipt_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")

                prefix = (["GNU GRUB", f"XOS GRUB {arch} slot A", efi] if mode == "grub" else [efi])
                boot("default", [*prefix, "[bootmgr] slot=A", *ready], ["BOOT_ERROR:", "[bootmgr] fallback"])
                select_b = (["GNU GRUB", f"XOS {arch} - slot B", 0.25, b"b", f"XOS GRUB {arch} slot B", efi]
                            if mode == "grub" else [efi, "[bootmgr] default=A", b"b"])
                boot("select_b", [*select_b, "[bootmgr] slot=B", *ready],
                     ["BOOT_ERROR:", "[bootmgr] slot=A", "[bootmgr] fallback"])
                boot("fallback", [*prefix, "[bootmgr] slot=A", "BOOT_ERROR: uefi_kernel_crc",
                                  "[bootmgr] fallback", "[bootmgr] slot=B", *ready],
                     corrupt=[tag + "A.ELF"])
                if mode == "direct":
                    boot("both_bad", [efi, "BOOT_ERROR: uefi_kernel_crc", "[bootmgr] fallback",
                                      "BOOT_ERROR: uefi_kernel_crc", "BOOT_ERROR: uefi_no_bootable_slot"],
                         ["[boot] event=kernel_enter", "exiting boot services"],
                         corrupt=[tag + "A.ELF", tag + "B.ELF"])
                    boot("bad_policy", [efi, "BOOT_ERROR: uefi_policy_invalid"],
                         ["[boot] event=kernel_enter", "exiting boot services"], corrupt=[tag + ".CFG"])
    report["status"] = "passed"
    receipt_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path, default=bm.DEFAULT_INPUTS)
    parser.add_argument("--output", type=Path, default=bm.DEFAULT_INPUTS / "matrix")
    parser.add_argument("--mode", choices=["direct", "grub", "both"], default="both")
    parser.add_argument("--arch", choices=[*bm.TAGS, "both"], default="both")
    args = parser.parse_args()
    run(args.inputs, args.output, ["direct", "grub"] if args.mode == "both" else [args.mode],
        list(bm.TAGS) if args.arch == "both" else [args.arch])
