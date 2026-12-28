#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Boot each PC slot's exact EFI kernel under BIOS, including its debug sections."""

import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from boot_manager_smoke import bm, create_fat32, guest, runtime, sha256, snapshot
from iso_dash_install import iso_files

ROOT = Path(__file__).resolve().parents[1]


def load_image(data):
    bm.check_kernel(data, "x86_64")
    entry, phoff = struct.unpack_from("<QQ", data, 24)
    stride, count = struct.unpack_from("<HH", data, 54)
    segments = []
    for i in range(count):
        kind, flags, offset, va, pa, size, memory, align = struct.unpack_from("<II6Q", data, phoff + i * stride)
        if kind == 1:
            segments.append(dict(flags=flags, virtual=va, physical=pa, file_size=size,
                                 memory_size=memory, alignment=align, sha256=bm.digest(data[offset:offset + size])))
    return dict(entry=entry, segments=segments)


def full_iso(base, manifest, scratch):
    # The optical reader enforces a compiled-in byte count. Reproduce the
    # original reader first, then change just that count in a temporary layout.
    layout = manifest["kernel_layout"].copy()
    kernel = base / "kernel.elf"
    stripped = base / manifest["boot_kernel"]
    original = base / "xos-install.iso"
    if (iso_files(original)["KERNEL.ELF"] != sha256(stripped) or
            layout["kernel_elf_bytes"] != stripped.stat().st_size or
            load_image(kernel.read_bytes()) != load_image(stripped.read_bytes())):
        raise ValueError("the normal BIOS image differs from the EFI load image")

    nasm = shutil.which(os.environ.get("NASM", "nasm"))
    if not nasm or sha256(Path(nasm)) != manifest["tools"]["executables"]["nasm"]["sha256"]:
        raise ValueError("use the PC build's NASM")
    loader = scratch / "loader.bin"
    source = ROOT / "src/boot/x86"
    for size in (layout["kernel_elf_bytes"], kernel.stat().st_size):
        (scratch / "kernel_layout.inc").write_text("".join(
            f"%define {name} {value}\n" for name, value in dict(layout, kernel_elf_bytes=size).items()))
        subprocess.run([nasm, "-f", "bin", "-Wall", "-Wno-reloc-abs-word", "-Wno-reloc-abs-dword", "-Werror",
                        "-I", str(source) + "/", "-I", str(scratch) + "/", "-o", loader,
                        source / "kernel_loader_iso_file.asm"], check=True, cwd=scratch)
        if (size == layout["kernel_elf_bytes"] and
                loader.read_bytes() != (base / "kernel_loader_iso_file.bin").read_bytes()):
            raise ValueError("BIOS reader could not be reproduced")

    config = json.loads((ROOT / "config/x86_64_bios.json").read_text())
    empty, iso = scratch / "empty.bin", scratch / "full.iso"
    empty.write_bytes(b"")
    subprocess.run([sys.executable, ROOT / "scripts/make_iso.py", "--boot", base / "boot_sector_iso.bin",
                    "--loader", loader, "--loader-slot", str(config["iso_loader_slot_bytes"]), "--kernel", empty,
                    "--file", f"KERNEL.ELF={kernel}", "--output", iso], check=True)
    if iso_files(iso)["KERNEL.ELF"] != sha256(kernel):
        raise ValueError("full ISO kernel changed")
    return iso, dict(standard_iso=sha256(original), standard_kernel=sha256(stripped),
                     full_iso=sha256(iso), full_kernel=sha256(kernel), full_loader=sha256(loader),
                     common_load_image=load_image(kernel.read_bytes()), original_loader_reproduced=True)


def run(inputs, rescue, output):
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise ValueError("choose an empty evidence directory")
    folders = {"direct": inputs / "direct", "grub": inputs / "grub_efi"}
    rescues = {"x86_64": rescue / "x86_64"}
    records = snapshot(inputs, ["x86_64"], rescues)
    report = dict(status="failed", inputs=records, runner=sha256(Path(__file__)), packages={}, slots={}, cases={})
    try:
        for mode, folder in folders.items():
            files, receipt = bm.verify(folder)
            if receipt["mode"] != mode:
                raise ValueError("wrong EFI package mode")
            report["packages"][mode] = receipt["sha256"]
            for slot, root in (("A", inputs), ("B", rescue)):
                item = receipt["targets"]["x86_64"]["slots"][slot]
                if (files[f"X64{slot}.ELF"] != (root / "x86_64/kernel.elf").read_bytes() or
                        item["build_id"] != records[f"x86_64_{slot}"]["build_id"]):
                    raise ValueError(f"EFI package differs from PC slot {slot}")
        for slot, root in (("A", inputs), ("B", rescue)):
            base = root / "x86_64"
            manifest = json.loads((base / "manifest.json").read_text())
            with tempfile.TemporaryDirectory(dir=output) as tmp:
                scratch = Path(tmp)
                iso, info = full_iso(base, manifest, scratch)
                report["slots"][slot] = info
                for cpus in (1, 4):
                    name = f"bios_{slot}_{cpus}cpu"
                    disk, log = scratch / f"{name}.img", output / f"{name}.log"
                    create_fat32(disk, 512)
                    cmd = bm.launch(folders["direct"], "x86_64", disk, cpus, iso)
                    steps = runtime("x86_64", manifest, cpus)
                    steps.insert(1, "[boot] event=boot_info_valid memory_map=complete")
                    serial = guest(cmd, ["[loader] firmware=bios target=x86_64", *steps],
                                   log, ["BOOT_ERROR:", "[uefi]", "[bootmgr]"])
                    if sha256(iso) != info["full_iso"] or serial != sha256(log):
                        raise ValueError("ISO or log changed during guest checks")
                    report["cases"][name] = dict(status="passed", build_id=manifest["build_id"], slot=slot,
                                                  cpus=cpus, log=log.name, serial_sha256=serial)
                    print(f"[identical-kernel] {name} PASS", flush=True)
        if (records != snapshot(inputs, ["x86_64"], rescues) or report["runner"] != sha256(Path(__file__)) or
                report["packages"] != {mode: bm.verify(folder)[1]["sha256"] for mode, folder in folders.items()}):
            raise ValueError("boot inputs changed during qualification")
        report["status"] = "passed"
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path, required=True)
    parser.add_argument("--rescue-inputs", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    run(args.inputs.resolve(), args.rescue_inputs.resolve(), args.output.resolve())
