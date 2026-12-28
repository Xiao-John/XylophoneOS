#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise native and GRUB boot selection, recovery and refusal on the same ESP."""

import argparse
import json
import os
from pathlib import Path
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import boot_manager as bm  # noqa: E402
from aarch64_boot_smoke import bind_native, sha256  # noqa: E402
from make_work_disk import create_fat32  # noqa: E402
from shell_launch_support import bind_system  # noqa: E402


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
            while time.monotonic() < end:
                if select.select([proc.stdout], [], [], 0.05)[0]:
                    block = os.read(proc.stdout.fileno(), 16384)
                    if not block:
                        raise EOFError(f"guest exited after final marker in {log.name}")
                    data.extend(block)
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


def runtime(arch, slot, cpus=1):
    steps = [f"[boot] event=kernel_enter arch={arch} build={slot['build_id']}",
             "[boot] event=runtime_checked bss=zero data=valid", "[boot] result=ready stage=E04"]
    if arch == "x86_64":
        steps.extend(["xos64> ", b"run\r"])
    steps.append(f"[smp] event=runtime online={cpus} ")
    if arch == "aarch64":
        steps.append("[virt] pl011 owner=el0")
        if slot.get("storage") == "denied":
            steps.append("maintenance: persistent recovery required")
    steps.append("xsh> ")
    if arch == "x86_64":
        steps.extend([b"demo quiet\r", "demo tasks stopped", "xsh> "])
    steps.extend([b"ps\r", "name=supervisor ", "xsh> "])
    if slot.get("storage") == "trusted-virtio":
        steps.extend([b"ls\r", "hello.elf size=", "xsh> "])
    return steps


def snapshot(inputs, arches, rescues):
    # A working ESP alone cannot qualify the current sources. Bind both slots
    # before entering firmware and recheck after the final shutdown.
    records = {}
    for arch in arches:
        bind = bind_native if arch == "aarch64" else bind_system
        for slot, folder in (("A", inputs / arch), ("B", rescues.get(arch, inputs / arch))):
            manifest = bind(folder)
            records[f"{arch}_{slot}"] = {
                "build_id": manifest["build_id"], "manifest": sha256(folder / "manifest.json"),
                "kernel": sha256(folder / "kernel.elf"), "sdk": sha256(folder / "sdk/manifest.json"),
            }
        loader = inputs / arch / ("BOOT" + bm.TAGS[arch] + ".EFI")
        records[arch + "_loader"] = sha256(loader)
        if arch == "x86_64":
            records["pc_uefi_manifest"] = sha256(inputs / arch / "uefi_manifest.json")
    return records


def exercise_maintenance(folder, inputs, arches, rescues, mode, original):
    """Build the image used for the B boot via the public maintenance commands."""
    def cli(*args):
        subprocess.run([sys.executable, ROOT / "scripts/boot_manager.py", *args],
                       stdout=subprocess.PIPE, check=True, timeout=60)

    activated = folder / "activated"
    with tempfile.TemporaryDirectory(dir=folder) as temporary:
        scratch = Path(temporary)
        current = scratch / "base"
        # Begin with two copies of the primary kernel. Apply the real rescue
        # inputs one by one, then reverse the selections back to the tested ESP.
        cli("pack", "--inputs", inputs, "--arch", "both" if len(arches) == 2 else arches[0],
            "--mode", mode, "--seconds", "0", "--output", current)
        for index, arch in enumerate(arches):
            output = activated if index == len(arches) - 1 else scratch / "partial"
            cli("update", current, "--arch", arch, "--from-build", rescues.get(arch, inputs / arch),
                "--activate", "--output", output)
            current = output
        _, receipt = bm.verify(activated)
        for arch, target in receipt["targets"].items():
            if target != dict(original["targets"][arch], default="B", seconds=0):
                raise ValueError(f"activation changed unexpected {arch} boot inputs")
        for arch in arches:
            output = scratch / f"rollback_{arch}"
            cli("select", current, "--arch", arch, "--default", "A", "--seconds", "3",
                "--output", output)
            current = output
        files, rollback = bm.verify(current)
        if rollback != original or bm.verify(folder)[1] != original:
            raise ValueError("rollback did not restore the original boot package")
        tree = scratch / "export"
        cli("export", current, "--output", tree)
        if files != {p.relative_to(tree).as_posix(): p.read_bytes() for p in tree.rglob("*") if p.is_file()}:
            raise ValueError("export changed boot files")
    return activated, receipt


def run(inputs, output, modes, arches, arm_rescue=None, pc_rescue=None):
    output.mkdir(parents=True, exist_ok=True)
    cases = {}
    rescues = {arch: folder for arch, folder in (("aarch64", arm_rescue), ("x86_64", pc_rescue))
               if folder is not None}
    report = {"cases": cases, "status": "running", "packages": {},
              "runner": sha256(Path(__file__)), "inputs": snapshot(inputs, arches, rescues)}
    receipt_path = output / "boot_matrix.json"

    def record(key, cmd, image, actions, forbidden=()):
        log = output / f"{key}.log"
        row = {"status": "failed", "image": sha256(image),
               "qemu": subprocess.check_output([cmd[0], "--version"], text=True).splitlines()[0],
               "qemu_sha256": sha256(Path(shutil.which(cmd[0]))),
               "machine": cmd[cmd.index("-machine") + 1], "cpu": cmd[cmd.index("-cpu") + 1],
               "cpus": int(cmd[cmd.index("-smp") + 1]), "memory": cmd[cmd.index("-m") + 1],
               "log": log.name}
        if "-bios" in cmd:
            row["firmware"] = sha256(Path(cmd[cmd.index("-bios") + 1]))
        elif any(arg.startswith("if=pflash,") for arg in cmd):
            row["firmware"] = sha256(Path(bm.run_qemu.find_ovmf_code()))
        cases[key] = row
        try:
            row["serial"] = guest(cmd, actions, log, forbidden)
            row["status"] = "passed"
            print(f"[bootmgr] {key} PASS", flush=True)
        except BaseException:
            report["status"] = "failed"
            raise
        finally:
            receipt_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")

    with tempfile.TemporaryDirectory(dir=output) as scratch:
        folder = Path(scratch)
        # Each ISA seeds hello.elf in its own native format.
        disks = {arch: folder / f"{arch}.img" for arch in arches}
        for disk in disks.values():
            create_fat32(disk, 512)
        for mode in modes:
            files, targets = bm.collect(inputs, arches, mode, "A", 3, rescue_builds=rescues)
            for arch in rescues:
                slots = targets[arch]["slots"]
                if slots["B"]["build_id"] == slots["A"]["build_id"]:
                    raise ValueError(f"select a distinct {arch} rescue build")
            package = bm.package(folder, files, targets, mode)
            for arch, info in targets.items():
                for slot, metadata in info["slots"].items():
                    original = report["inputs"][f"{arch}_{slot}"]
                    if metadata["build_id"] != original["build_id"] or metadata["sha256"] != original["kernel"]:
                        raise ValueError(f"slot changed during packaging: {arch} {slot}")
            report["packages"][mode] = {"sha256": package["sha256"], "targets": targets}
            alternate_folder, activated = exercise_maintenance(folder, inputs, arches, rescues, mode, package)
            report["packages"][mode + "_activated"] = {
                "sha256": activated["sha256"], "targets": activated["targets"],
                "maintenance": "pack_update_activate_rollback_export_passed"}
            for arch in arches:
                tag = bm.TAGS[arch]
                slots = targets[arch]["slots"]
                efi = "[uefi] XOS UEFI loader starting"

                def boot(name, actions, forbidden=(), *, corrupt=(), variant=None, cpus=1):
                    image = folder / bm.IMAGE
                    if corrupt or variant is not None:
                        # Only these negative cases intentionally bypass offline verification.
                        if variant is not None:
                            image = folder / "variant.img"
                            bm.emit(image, variant)
                        else:
                            blob = bytearray(image.read_bytes())
                            for part in corrupt:
                                blob[package["files"][part]["offset"]] ^= 1
                            image = folder / "variant.img"
                            image.write_bytes(blob)
                        command = (bm.run_aarch64.qemu_command(image, disks[arch]) if arch == "aarch64" else
                                   bm.run_qemu.qemu_command(image, uefi=True, work_disk=disks[arch]))
                    else:
                        command = bm.launch(folder, arch, disks[arch], cpus, None)
                    record(f"{mode}_{arch}_{name}", command, image, actions, forbidden)

                prefix = (["GNU GRUB", f"XOS GRUB {arch} slot A", efi] if mode == "grub" else [efi])
                boot("default", [*prefix, "[bootmgr] slot=A", *runtime(arch, slots["A"])],
                     ["BOOT_ERROR:", "[bootmgr] fallback"])
                select_b = (["GNU GRUB", f"XOS {arch} - slot B", 0.25, b"b", f"XOS GRUB {arch} slot B", efi]
                            if mode == "grub" else [efi, "[bootmgr] default=A", b"b"])
                boot("select_b", [*select_b, "[bootmgr] slot=B", *runtime(arch, slots["B"])],
                     ["BOOT_ERROR:", "[bootmgr] slot=A", "[bootmgr] fallback"])
                active_prefix = [f"XOS GRUB {arch} slot B", efi] if mode == "grub" else [efi]
                record(f"{mode}_{arch}_activated", bm.launch(alternate_folder, arch, disks[arch], 1, None),
                       alternate_folder / bm.IMAGE,
                       [*active_prefix, "[bootmgr] slot=B", *runtime(arch, slots["B"])],
                       ["BOOT_ERROR:", "[bootmgr] slot=A", "[bootmgr] fallback", "[bootmgr] default="])
                if mode == "direct":
                    boot("escape", [efi, "[bootmgr] default=A", b"\x1b", "[bootmgr] return=firmware", "Shell> "],
                         ["BOOT_ERROR:", "[bootmgr] slot=", "[boot] event=kernel_enter", "exiting boot services"])
                else:
                    # GRUB exits successfully, so edk2 enters its setup UI.
                    # EFI_ABORTED from the native menu falls through to Shell.
                    boot("firmware", ["GNU GRUB", "Return to firmware", 0.25, b"\x1b[B",
                                      f"*XOS {arch} - slot B", b"\x1b[B", "*Return to firmware", b"\r",
                                      '"UiApp"', "Boot Maintenance Manager"],
                         ["BOOT_ERROR:", "XOS GRUB ", efi, "[boot] event=kernel_enter"])
                boot("fallback", [*prefix, "[bootmgr] slot=A", "BOOT_ERROR: uefi_kernel_crc",
                                  "[bootmgr] fallback", "[bootmgr] slot=B", *runtime(arch, slots["B"])],
                     corrupt=[tag + "A.ELF"])
                boot("fallback_from_b", [*select_b, "[bootmgr] slot=B", "BOOT_ERROR: uefi_kernel_crc",
                                         "[bootmgr] fallback", "[bootmgr] slot=A", *runtime(arch, slots["A"])],
                     corrupt=[tag + "B.ELF"])
                missing = files.copy()
                del missing[tag + "A.ELF"]
                boot("missing_a", [*prefix, "[bootmgr] slot=A", "BOOT_ERROR: uefi_kernel_read",
                                   "[bootmgr] fallback", "[bootmgr] slot=B", *runtime(arch, slots["B"])],
                     variant=missing)
                wrong = files.copy()
                invalid = bytearray(files[tag + "A.ELF"])
                struct.pack_into("<H", invalid, 18, 62 if arch == "aarch64" else 183)
                wrong[tag + "A.ELF"] = invalid
                bm.refresh(wrong, targets, mode)  # valid CRC, wrong e_machine
                boot("wrong_machine", [*prefix, "[bootmgr] slot=A", "BOOT_ERROR: uefi_kernel_elf",
                                       "[bootmgr] fallback", "[bootmgr] slot=B", *runtime(arch, slots["B"])],
                     ["BOOT_ERROR: uefi_kernel_crc"], variant=wrong)
                boot("both_bad", [*prefix, "BOOT_ERROR: uefi_kernel_crc", "[bootmgr] fallback",
                                  "BOOT_ERROR: uefi_kernel_crc", "BOOT_ERROR: uefi_no_bootable_slot"],
                     ["[boot] event=kernel_enter", "exiting boot services"],
                     corrupt=[tag + "A.ELF", tag + "B.ELF"])
                boot("bad_policy", [*prefix, "BOOT_ERROR: uefi_policy_invalid"],
                     ["[boot] event=kernel_enter", "exiting boot services"], corrupt=[tag + ".CFG"])
                if arch == "x86_64":
                    boot("smp", [*prefix, "[bootmgr] slot=A", *runtime(arch, slots["A"], 4)],
                         ["BOOT_ERROR:", "[bootmgr] fallback"], cpus=4)
        if "x86_64" in arches:
            arch = "x86_64"
            base = inputs / arch
            manifest = json.loads((base / "manifest.json").read_text())
            image = base / "xos-install.iso"
            if bm.digest(image.read_bytes()) != manifest["artifacts"][image.name]["sha256"]:
                raise ValueError("BIOS ISO differs from the tested PC build")
            for count in (1, 4):
                record(f"bios_x86_64_{count}cpu", bm.launch(folder, arch, disks[arch], count, image),
                       image, runtime(arch, manifest, count), ("BOOT_ERROR:", "[uefi]"))
    if snapshot(inputs, arches, rescues) != report["inputs"] or sha256(Path(__file__)) != report["runner"]:
        raise ValueError("boot matrix inputs changed during qualification")
    report["status"] = "passed"
    receipt_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path, default=bm.DEFAULT_INPUTS)
    parser.add_argument("--output", type=Path, default=bm.DEFAULT_INPUTS / "matrix")
    parser.add_argument("--mode", choices=["direct", "grub", "both"], default="both")
    parser.add_argument("--arch", choices=[*bm.TAGS, "both"], default="both")
    parser.add_argument("--arm-rescue", type=Path, help="different native AArch64 build for slot B")
    parser.add_argument("--pc-rescue", type=Path, help="different x86-64 build for slot B")
    args = parser.parse_args()
    run(args.inputs, args.output, ["direct", "grub"] if args.mode == "both" else [args.mode],
        list(bm.TAGS) if args.arch == "both" else [args.arch], args.arm_rescue, args.pc_rescue)
