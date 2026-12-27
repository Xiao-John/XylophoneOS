#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build, verify, maintain and launch XOS boot media without mounting a disk."""

import argparse
import json
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

from build_uefi import build_fat32_esp_image
import grub_efi
from grub_efi import digest
import run_aarch64
import run_qemu

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_INPUTS = ROOT / "build/boot"
TAGS = {"aarch64": "AA64", "x86_64": "X64"}
MACHINES = {"aarch64": (183, 0xaa64), "x86_64": (62, 0x8664)}
POLICY = struct.Struct("<8sBBBBII")
IMAGE = "esp.img"
RECEIPT = "boot.json"
MIB = 1024 * 1024


def check_pe(data, arch):
    if len(data) < 64 or data[:2] != b"MZ":
        raise ValueError("missing DOS header")
    pe, = struct.unpack_from("<I", data, 60)
    if (pe + 96 > len(data) or data[pe:pe + 4] != b"PE\0\0" or
            struct.unpack_from("<H", data, pe + 4)[0] != MACHINES[arch][1] or
            struct.unpack_from("<H", data, pe + 24)[0] != 0x20b or
            struct.unpack_from("<H", data, pe + 92)[0] != 10):
        raise ValueError(f"expected {arch} PE32+ EFI application")


def check_kernel(data, arch):
    if (not 64 <= len(data) <= 64 * MIB or data[:7] != b"\x7fELF\x02\x01\x01" or
            struct.unpack_from("<HHI", data, 16) != (2, MACHINES[arch][0], 1)):
        raise ValueError(f"expected {arch} little-endian ELF64 kernel")
    entry, phoff = struct.unpack_from("<QQ", data, 24)
    size, stride, count = struct.unpack_from("<HHH", data, 52)
    start, limit = ((0x42000000, 0x44000000) if arch == "aarch64" else (0x100000, 0x40000000))
    bias = 0xffff000000000000 if arch == "aarch64" and entry != start else 0
    if (entry != start + bias or size != 64 or stride != 56 or not 1 <= count <= 32 or
            phoff < 64 or phoff % 8 or phoff + stride * count > len(data)):
        raise ValueError("invalid kernel entry or program header table")
    ranges = []
    covered = False
    for offset in range(phoff, phoff + stride * count, stride):
        kind, flags, pos, va, pa, file_size, mem_size, align = struct.unpack_from("<II6Q", data, offset)
        if kind != 1:
            continue
        if file_size > mem_size:
            raise ValueError("kernel segment has excess file data")
        if not mem_size:
            continue
        lo, hi = pa & ~4095, (pa + mem_size + 4095) & ~4095
        if (pos + file_size > len(data) or va != pa + bias or lo < start or hi > limit or
                flags & 3 == 3 or (align > 1 and (align & (align - 1) or va % align != pos % align)) or
                len(ranges) >= 8 or any(lo < b and a < hi for a, b in ranges)):
            raise ValueError("invalid kernel load segment")
        ranges.append((lo, hi))
        covered |= bool(flags & 1 and va <= entry < va + file_size)
    if not covered:
        raise ValueError("entry is outside executable file data")


def read_kernel(folder, arch):
    manifest = json.loads(build_member(folder, "manifest.json"))
    data = build_member(folder, "kernel.elf")
    if manifest["artifacts"]["kernel.elf"] != {"bytes": len(data), "sha256": digest(data)}:
        raise ValueError(f"kernel does not match the {arch} build manifest")
    check_kernel(data, arch)
    info = {"build_id": manifest["build_id"], "sha256": digest(data)}
    if arch == "aarch64":
        # Earlier virt kernels are usable as rescue images. Missing or unknown
        # stages must never bypass native profile validation.
        stage = manifest.get("stage")
        fields = ("arch", "platform", "firmware", "stage", "tools", "sources")
        identity = {key: manifest.get(key) for key in fields}
        if stage == "native":
            trusted = manifest.get("trusted_virtio")
            if type(trusted) is not bool:
                raise ValueError("missing native virt storage profile")
            identity["trusted_virtio"] = trusted
            info["storage"] = "trusted-virtio" if trusted else "denied"
        elif stage not in ("A0", "A1") or "trusted_virtio" in manifest:
            raise ValueError("unknown AArch64 boot profile")
        if ((identity["arch"], identity["platform"], identity["firmware"]) != (arch, "virt", "uefi") or
                not all(isinstance(identity[k], dict) and identity[k] for k in ("tools", "sources")) or
                digest(json.dumps(identity, sort_keys=True).encode())[:16] != info["build_id"]):
            raise ValueError("inconsistent AArch64 virt profile")
    else:
        source = manifest.get("source_sha256")
        if (not isinstance(source, str) or not re.fullmatch(r"[0-9a-f]{64}", source) or
                source[:16] != info["build_id"]):
            raise ValueError("inconsistent PC build identity")
    return data, info


def build_member(folder, name):
    path = folder / name
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"expected a regular build input: {name}")
    return path.read_bytes()


def read_loader(folder, arch, kernel):
    name = f"BOOT{TAGS[arch]}.EFI"
    data = build_member(folder, name)
    manifest = json.loads(build_member(folder, "manifest.json" if arch == "aarch64" else "uefi_manifest.json"))
    if arch == "aarch64" and manifest.get("stage") not in ("A1", "native"):
        raise ValueError("the A0 EFI loader only accepts KERNEL.ELF, use its kernel in a rescue slot")
    if (manifest.get("arch") != arch or (arch == "x86_64" and manifest.get("version") != 1) or
            manifest["artifacts"].get(name) != {"bytes": len(data), "sha256": digest(data)} or
            manifest["artifacts"].get("kernel.elf") != {"bytes": len(kernel), "sha256": digest(kernel)}):
        raise ValueError(f"EFI loader does not match the {arch} build manifest")
    check_pe(data, arch)
    return data


def policy(info, files):
    if (info["default"] not in ("A", "B") or type(info["seconds"]) is not int or
            not 0 <= info["seconds"] <= 30 or sorted(info["slots"]) != ["A", "B"]):
        raise ValueError("invalid boot policy")
    return POLICY.pack(b"XOSBOOT1", int(info["default"] == "B"), info["seconds"], 3, 0,
                       *(zlib.crc32(files[info["tag"] + slot + ".ELF"]) for slot in "AB"))


def refresh(files, targets, mode):
    for info in targets.values():
        files[info["tag"] + ".CFG"] = policy(info, files)
    if mode == "grub":
        files["EFI/DEBIAN/GRUB.CFG"] = grub_efi.menu(targets)


def collect(inputs, arches, mode, default, seconds, rescue=None, dash=None, *, rescue_builds=None):
    files, targets = {}, {}
    rescue_builds = rescue_builds or {}
    if (rescue and rescue_builds) or not set(rescue_builds) <= set(arches):
        raise ValueError("select one rescue source per included architecture")
    for arch in sorted(arches):
        tag = TAGS[arch]
        base = inputs / arch
        slots = {}
        files[tag + "A.ELF"], slots["A"] = read_kernel(base, arch)
        efi = read_loader(base, arch, files[tag + "A.ELF"])
        other = rescue / arch if rescue else rescue_builds.get(arch, base)
        files[tag + "B.ELF"], slots["B"] = read_kernel(other, arch)
        removable = f"EFI/BOOT/BOOT{tag}.EFI"
        if mode == "grub":
            files[removable] = grub_efi.prepare(inputs / "grub", arch)
            files[f"EFI/BOOT/XOS{tag}.EFI"] = efi
        else:
            files[removable] = efi
        targets[arch] = dict(tag=tag, default=default, seconds=seconds, slots=slots)
    if dash:
        if "x86_64" not in targets or not 0 < dash.stat().st_size <= 64 * MIB:
            raise ValueError("DASH.ELF requires a PC target and 1..64 MiB of payload space")
        files["DASH.ELF"] = dash.read_bytes()
    if mode == "grub":
        files["GRUB.TXT"] = (ROOT / "licenses/grub_debian_copyright.txt").read_bytes()
        files["GPL3.TXT"] = (ROOT / "src/ports/gcc/upstream/GCC-COPYING3").read_bytes()
        files["GRUB.JSN"] = grub_efi.LOCK_PATH.read_bytes()
    refresh(files, targets, mode)
    return files, targets


def check_contents(files, targets, mode):
    if mode not in ("direct", "grub") or not targets or not set(targets) <= TAGS.keys():
        raise ValueError("unknown boot profile")
    expected = set()
    for arch, info in targets.items():
        tag = TAGS[arch]
        if info["tag"] != tag or files[tag + ".CFG"] != policy(info, files):
            raise ValueError("ESP policy mismatch")
        expected.add(tag + ".CFG")
        for slot in "AB":
            name = tag + slot + ".ELF"
            check_kernel(files[name], arch)
            metadata = info["slots"][slot]
            if not isinstance(metadata.get("build_id"), str) or not re.fullmatch(
                    r"[0-9a-f]{16}", metadata["build_id"]):
                raise ValueError("invalid kernel build ID")
            if "storage" in metadata and (arch != "aarch64" or
                                          metadata["storage"] not in ("denied", "trusted-virtio")):
                raise ValueError("invalid storage profile")
            if digest(files[name]) != metadata["sha256"]:
                raise ValueError(f"wrong {arch} slot {slot}")
            expected.add(name)
        loader = f"EFI/BOOT/BOOT{tag}.EFI"
        expected.add(loader)
        check_pe(files[loader], arch)
        if mode == "grub":
            if digest(files[loader]) != grub_efi.LOCK[arch]["efi_sha256"]:
                raise ValueError("unexpected GRUB executable")
            loader = f"EFI/BOOT/XOS{tag}.EFI"
            expected.add(loader)
            check_pe(files[loader], arch)
    if "x86_64" in targets and "DASH.ELF" in files:
        expected.add("DASH.ELF")
    if mode == "grub":
        requirements = {"EFI/DEBIAN/GRUB.CFG": grub_efi.menu(targets),
                        "GRUB.JSN": grub_efi.LOCK_PATH.read_bytes(),
                        "GRUB.TXT": (ROOT / "licenses/grub_debian_copyright.txt").read_bytes(),
                        "GPL3.TXT": (ROOT / "src/ports/gcc/upstream/GCC-COPYING3").read_bytes()}
        for path, data in requirements.items():
            if files[path] != data:
                raise ValueError(f"GRUB content mismatch for {path}")
            expected.add(path)
    if set(files) != expected:
        raise ValueError("unexpected boot media contents")


def emit(image, files):
    # With 512-byte clusters, reserve two FAT copies, the MBR gap and directories.
    size = max(36, 3 + (sum(map(len, files.values())) * 102 // 100 + MIB - 1) // MIB)
    if size > 384:
        raise ValueError("boot media is too large")
    return build_fat32_esp_image(image, {tuple(n.split("/")): files[n] for n in sorted(files)}, size)


def package(folder, files, targets, mode):
    check_contents(files, targets, mode)
    folder.mkdir(parents=True, exist_ok=True)
    for name in (IMAGE, RECEIPT):
        if (folder / name).is_symlink() or ((folder / name).exists() and not (folder / name).is_file()):
            raise ValueError("expected a regular boot package output")
    with tempfile.TemporaryDirectory(prefix=".boot_", dir=folder) as temp:
        stage = Path(temp)
        offsets = emit(stage / IMAGE, files)
        receipt = dict(version=1, mode=mode, targets=targets,
                       sha256=digest((stage / IMAGE).read_bytes()),
                       files={n: dict(offset=offsets[n], bytes=len(data), sha256=digest(data))
                              for n, data in files.items()})
        (stage / RECEIPT).write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n")
        verify(stage)
        for name in (IMAGE, RECEIPT):
            (stage / name).replace(folder / name)
    return receipt


def verify(folder):
    if (folder / RECEIPT).is_symlink() or (folder / IMAGE).is_symlink():
        raise ValueError("boot package members must be regular files")
    receipt = json.loads((folder / RECEIPT).read_text())
    path = folder / IMAGE
    if (receipt["version"] != 1 or not path.is_file() or
            not 36 * MIB <= path.stat().st_size <= 384 * MIB or len(receipt["files"]) > 24):
        raise ValueError("invalid boot package geometry")
    blob = path.read_bytes()
    if digest(blob) != receipt["sha256"]:
        raise ValueError("ESP digest mismatch")
    files = {}
    for name, info in receipt["files"].items():
        offset, size = info["offset"], info["bytes"]
        if (type(offset) is not int or type(size) is not int or not 0 < size <= 64 * MIB or
                offset < MIB or offset % 512 or offset + size > len(blob)):
            raise ValueError("invalid ESP extent")
        data = blob[offset:offset + size]
        if digest(data) != info["sha256"]:
            raise ValueError(f"ESP member digest mismatch for {name}")
        files[name] = data
    check_contents(files, receipt["targets"], receipt["mode"])
    # Rebuild from the recovered bytes. This checks both FATs, directories,
    # allocation chains, the boot sector and unused space, not just file data.
    with tempfile.TemporaryDirectory(prefix="xos_verify_") as temporary:
        copy = Path(temporary) / IMAGE
        offsets = emit(copy, files)
        if offsets != {n: i["offset"] for n, i in receipt["files"].items()} or copy.read_bytes() != blob:
            raise ValueError("noncanonical or corrupted FAT image")
    return files, receipt


def build(inputs, arches, trusted_virtio=False):
    if trusted_virtio and "aarch64" not in arches:
        raise ValueError("--trusted-virtio requires an AArch64 target")
    for arch in arches:
        dest = inputs / arch
        arm_options = ["--trusted-virtio"] if trusted_virtio else []
        commands = [["build_aarch64.py", "--build-dir", dest, *arm_options]] if arch == "aarch64" else [
            ["build.py", "--output-dir", dest], ["build_uefi.py", "--build-dir", dest]]
        for script, *args in commands:
            subprocess.run([sys.executable, ROOT / "scripts" / script, *args], cwd=ROOT, check=True)


def launch(folder, arch, work_disk, cpus, bios):
    if work_disk and (not work_disk.is_file() or work_disk.is_symlink()):
        raise ValueError("work disk must be a regular image")
    if bios:
        if arch != "x86_64" or not bios.is_file():
            raise ValueError("BIOS requires an existing x86-64 ISO")
        image = bios
    else:
        _, receipt = verify(folder)
        if arch not in receipt["targets"]:
            raise ValueError("requested architecture is absent from this ESP")
        image = folder / IMAGE
    if work_disk and image.samefile(work_disk):
        raise ValueError("boot and data volumes must be distinct")
    if arch == "aarch64":
        if cpus != 1:
            raise ValueError("the AArch64 virt profile requires one CPU")
        return run_aarch64.qemu_command(image, work_disk)
    return run_qemu.qemu_command(image, iso=bool(bios), uefi=not bios, work_disk=work_disk, cpus=cpus)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    for name in ("fetch-grub", "build", "pack", "verify", "inspect", "select", "update", "export", "run"):
        cmd = commands.add_parser(name)
        if name in ("fetch-grub", "build", "pack"):
            cmd.add_argument("--inputs", type=Path, default=DEFAULT_INPUTS)
            cmd.add_argument("--arch", choices=[*TAGS, "both"], default="both")
        else:
            cmd.add_argument("folder", type=Path)
        if name == "build":
            cmd.add_argument("--trusted-virtio", action="store_true",
                             help="enable the ARM Files service's unisolated DMA grant at PCI 00:02.0")
        if name in ("build", "pack", "select", "update", "export"):
            cmd.add_argument("--output", type=Path, required=True)
        if name in ("build", "pack"):
            cmd.add_argument("--mode", choices=("direct", "grub"), default="direct")
            cmd.add_argument("--default", choices=("A", "B"), default="A")
            cmd.add_argument("--seconds", type=int, default=3)
            rescues = cmd.add_mutually_exclusive_group()
            rescues.add_argument("--rescue-inputs", type=Path)
            rescues.add_argument("--rescue-build", metavar=("ARCH", "BUILD_DIR"), nargs=2, action="append",
                                 default=[], help="use this alternate kernel in slot B (once per target)")
            cmd.add_argument("--dash", type=Path)
        if name in ("select", "update", "run"):
            cmd.add_argument("--arch", choices=TAGS, required=True)
        if name == "select":
            cmd.add_argument("--default", choices=("A", "B"), required=True)
            cmd.add_argument("--seconds", type=int)
        if name == "update":
            cmd.add_argument("--from-build", type=Path, required=True)
            cmd.add_argument("--activate", action="store_true")
        if name == "run":
            cmd.add_argument("--work-disk", type=Path)
            cmd.add_argument("--cpus", choices=(1, 2, 4), type=int, default=1)
            cmd.add_argument("--bios-iso", type=Path)
    args = parser.parse_args()
    if args.action in ("fetch-grub", "build", "pack"):
        arches = list(TAGS) if args.arch == "both" else [args.arch]
        if args.action == "fetch-grub":
            for arch in arches:
                data = grub_efi.prepare(args.inputs / "grub", arch, download=True)
                print(f"[grub] {arch} {grub_efi.LOCK['version']} sha256={digest(data)}")
            return
        if not 0 <= args.seconds <= 30:
            parser.error("menu timeout must be in 0..30 seconds")
        rescue_builds = {}
        for arch, path in args.rescue_build:
            if arch not in arches or arch in rescue_builds:
                parser.error("select one rescue build per included architecture")
            rescue_builds[arch] = Path(path)
        if args.action == "build":
            if any((args.inputs / arch).resolve() == path.resolve() for arch, path in rescue_builds.items()) or (
                    args.rescue_inputs and args.rescue_inputs.resolve() == args.inputs.resolve()):
                parser.error("choose rescue builds outside the build destinations")
            build(args.inputs.resolve(), arches, args.trusted_virtio)
        files, targets = collect(args.inputs, arches, args.mode, args.default, args.seconds,
                                 args.rescue_inputs, args.dash, rescue_builds=rescue_builds)
        receipt = package(args.output, files, targets, args.mode)
    elif args.action == "run":
        command = launch(args.folder, args.arch, args.work_disk, args.cpus, args.bios_iso)
        raise SystemExit(subprocess.call(command))
    else:
        files, receipt = verify(args.folder)
        if args.action == "inspect":
            print(json.dumps(receipt, indent=2, sort_keys=True))
            return
        if args.action == "export":
            args.output.mkdir(parents=True, exist_ok=False)
            for name, data in files.items():
                path = args.output / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
        if args.action in ("select", "update"):
            if args.folder.resolve() == args.output.resolve():
                raise ValueError("choose a separate output to preserve the previous boot package")
            targets = receipt["targets"]
            info = targets[args.arch]
            if args.action == "select":
                info["default"] = args.default
                if args.seconds is not None:
                    info["seconds"] = args.seconds
            else:
                slot = "B" if info["default"] == "A" else "A"
                data, info["slots"][slot] = read_kernel(args.from_build, args.arch)
                files[info["tag"] + slot + ".ELF"] = data
                if args.activate:
                    info["default"] = slot
            refresh(files, targets, receipt["mode"])
            receipt = package(args.output, files, targets, receipt["mode"])
    print(f"[bootmgr] {args.action} {receipt['mode']} {','.join(receipt['targets'])} "
          f"sha256={receipt['sha256']}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, struct.error) as error:
        raise SystemExit(f"boot manager: {error}") from error
    except KeyboardInterrupt:
        pass
