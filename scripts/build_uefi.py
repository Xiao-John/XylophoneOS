# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build XOS UEFI bootloader (BOOTX64.EFI) and FAT32 EFI System Partition image."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import elf_to_efi  # noqa: E402


def find_clang() -> str:
    env = os.environ.get("CLANG")
    if env:
        return env
    for candidate in ("/opt/homebrew/opt/llvm/bin/clang", "/usr/local/opt/llvm/bin/clang", "clang"):
        found = shutil.which(candidate)
        if found:
            return found
    raise SystemExit("clang not found; install Homebrew llvm or set CLANG")


def find_ld() -> str:
    env = os.environ.get("XOS_LD")
    if env:
        return env
    for candidate in ("x86_64-elf-ld", "/opt/homebrew/bin/x86_64-elf-ld"):
        found = shutil.which(candidate)
        if found:
            return found
    raise SystemExit("x86_64-elf-ld not found")


def build_bootx64_efi(build_dir: Path) -> Path:
    clang = find_clang()
    ld = find_ld()
    obj = build_dir / "uefi_efi_main.o"
    elf = build_dir / "bootx64.elf"
    efi = build_dir / "BOOTX64.EFI"
    src = ROOT / "src/boot/uefi/efi_main.cpp"
    ld_script = ROOT / "src/boot/uefi/uefi_x86_64.ld"

    compile_cmd = [
        clang,
        "--target=x86_64-none-elf",
        "-std=c++20",
        "-O2",
        "-ffreestanding",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-stack-protector",
        "-fno-builtin",
        "-fvisibility=hidden",
        "-mno-red-zone",
        "-mno-mmx",
        "-mno-sse",
        "-mno-sse2",
        "-fPIC",
        "-fshort-wchar",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I", str(ROOT / "src/kernel/include"),
        "-I", str(ROOT / "src/shared/include"),
        "-I", str(ROOT / "src/boot/uefi"),
        "-c", str(src),
        "-o", str(obj),
    ]
    subprocess.run(compile_cmd, check=True)

    link_cmd = [
        ld,
        "-nostdlib",
        "-shared",
        "-Bsymbolic",
        "-T", str(ld_script),
        str(obj),
        "-o", str(elf),
    ]
    subprocess.run(link_cmd, check=True)

    elf_to_efi.convert_elf_to_efi(elf, efi)
    return efi


def format_83(name: str) -> bytes:
    upper = name.upper()
    if "." in upper:
        stem, ext = upper.split(".", 1)
    else:
        stem, ext = upper, ""
    if len(stem) > 8 or len(ext) > 3:
        raise ValueError(f"FAT 8.3 name too long: {name}")
    return (stem.ljust(8) + ext.ljust(3)).encode("ascii")


def make_dir_entry(name83: bytes, attr: int, first_cluster: int, size: int) -> bytes:
    return struct.pack(
        "<11sBBBHHHHHHHL",
        name83,
        attr,
        0,
        0,
        0, 0, 0,
        (first_cluster >> 16) & 0xFFFF,
        0, 0,
        first_cluster & 0xFFFF,
        size,
    )


def build_fat32_esp_image(output: Path, files: dict[tuple[str, ...], bytes], size_mib: int = 36) -> None:
    """Create a minimal GPT-less (superfloppy) or MBR-partitioned FAT32 ESP image.

    OVMF natively mounts MBR-partitioned disks with a single partition of type 0xEF
    (EFI System Partition) formatted as FAT32.
    """
    sector_size = 512
    part_start_lba = 2048
    total_sectors = (size_mib * 1024 * 1024) // sector_size
    part_sectors = total_sectors - part_start_lba

    sectors_per_cluster = 1
    reserved_sectors = 32
    num_fats = 2
    # FAT32 needs >= 65525 clusters. 33 MiB -> ~65536 sectors -> > 65525 clusters at 1 sector/cluster.
    fat_sectors = ((part_sectors - reserved_sectors) * 4 + (sector_size - 1)) // sector_size
    data_start_sector = reserved_sectors + num_fats * fat_sectors
    cluster_count = (part_sectors - data_start_sector) // sectors_per_cluster
    if cluster_count < 65525:
        raise ValueError(f"FAT32 requires >= 65525 clusters, got {cluster_count}")

    img = bytearray(total_sectors * sector_size)

    # MBR with one 0xEF EFI System Partition
    struct.pack_into(
        "<BBBBBBBBII",
        img,
        446,
        0x00, 0xFE, 0xFF, 0xFF,
        0xEF,  # EFI System Partition
        0xFE, 0xFF, 0xFF,
        part_start_lba,
        part_sectors,
    )
    img[510] = 0x55
    img[511] = 0xAA

    part_off = part_start_lba * sector_size

    # FAT32 Boot Sector (BPB)
    bpb = bytearray(sector_size)
    bpb[0:3] = b"\xEB\x58\x90"
    bpb[3:11] = b"XOSUEFI "
    struct.pack_into("<H", bpb, 11, sector_size)
    bpb[13] = sectors_per_cluster
    struct.pack_into("<H", bpb, 14, reserved_sectors)
    bpb[16] = num_fats
    struct.pack_into("<H", bpb, 17, 0)
    struct.pack_into("<H", bpb, 19, 0)
    bpb[21] = 0xF8
    struct.pack_into("<H", bpb, 22, 0)
    struct.pack_into("<H", bpb, 24, 63)
    struct.pack_into("<H", bpb, 26, 255)
    struct.pack_into("<I", bpb, 28, part_start_lba)
    struct.pack_into("<I", bpb, 32, part_sectors)
    struct.pack_into("<I", bpb, 36, fat_sectors)
    struct.pack_into("<H", bpb, 40, 0)
    struct.pack_into("<H", bpb, 42, 0)
    struct.pack_into("<I", bpb, 44, 2)  # Root cluster = 2
    struct.pack_into("<H", bpb, 48, 1)  # FSInfo sector = 1
    struct.pack_into("<H", bpb, 50, 6)  # Backup boot sector = 6
    bpb[64] = 0x80
    bpb[66] = 0x29
    struct.pack_into("<I", bpb, 67, 0x584F5331)
    bpb[71:82] = b"XOS_ESP    "
    bpb[82:90] = b"FAT32   "
    bpb[510] = 0x55
    bpb[511] = 0xAA
    img[part_off:part_off + sector_size] = bpb
    img[part_off + 6 * sector_size:part_off + 7 * sector_size] = bpb

    # FSInfo sector
    fsinfo = bytearray(sector_size)
    struct.pack_into("<I", fsinfo, 0, 0x41615252)
    struct.pack_into("<I", fsinfo, 484, 0x61417272)
    struct.pack_into("<I", fsinfo, 488, 0xFFFFFFFF)
    struct.pack_into("<I", fsinfo, 492, 0xFFFFFFFF)
    fsinfo[510] = 0x55
    fsinfo[511] = 0xAA
    img[part_off + sector_size:part_off + 2 * sector_size] = fsinfo

    fat = [0] * (cluster_count + 2)
    fat[0] = 0x0FFFFFF8
    fat[1] = 0x0FFFFFFF
    next_cluster = 2

    def alloc_chain(byte_len: int) -> int:
        nonlocal next_cluster
        needed = max(1, (byte_len + sector_size - 1) // sector_size)
        first = next_cluster
        for i in range(needed):
            c = next_cluster
            next_cluster += 1
            fat[c] = (c + 1) if i + 1 < needed else 0x0FFFFFFF
        return first

    def write_cluster_data(first_cluster: int, payload: bytes) -> None:
        c = first_cluster
        pos = 0
        while pos < len(payload):
            chunk = payload[pos:pos + sector_size]
            off = part_off + (data_start_sector + (c - 2) * sectors_per_cluster) * sector_size
            img[off:off + len(chunk)] = chunk
            pos += len(chunk)
            nxt = fat[c]
            if nxt >= 0x0FFFFFF8:
                break
            c = nxt

    # Build directory tree: root (cluster 2), EFI (cluster 3), EFI/BOOT (cluster 4)
    root_cluster = alloc_chain(sector_size)
    efi_cluster = alloc_chain(sector_size)
    boot_cluster = alloc_chain(sector_size)

    root_entries = bytearray()
    root_entries += make_dir_entry(b"XOS_ESP    ", 0x08, 0, 0)  # volume label
    root_entries += make_dir_entry(format_83("EFI"), 0x10, efi_cluster, 0)

    efi_entries = bytearray()
    efi_entries += make_dir_entry(b".          ", 0x10, efi_cluster, 0)
    efi_entries += make_dir_entry(b"..         ", 0x10, 0, 0)
    efi_entries += make_dir_entry(format_83("BOOT"), 0x10, boot_cluster, 0)

    boot_entries = bytearray()
    boot_entries += make_dir_entry(b".          ", 0x10, boot_cluster, 0)
    boot_entries += make_dir_entry(b"..         ", 0x10, efi_cluster, 0)

    for parts, content in files.items():
        first = alloc_chain(len(content))
        write_cluster_data(first, content)
        entry = make_dir_entry(format_83(parts[-1]), 0x20, first, len(content))
        if len(parts) == 1:
            root_entries += entry
        elif parts[:-1] == ("EFI", "BOOT"):
            boot_entries += entry
        else:
            raise ValueError(f"Unsupported ESP directory path: {parts}")

    write_cluster_data(root_cluster, bytes(root_entries))
    write_cluster_data(efi_cluster, bytes(efi_entries))
    write_cluster_data(boot_cluster, bytes(boot_entries))

    # Write both FAT copies
    fat_bytes = bytearray(fat_sectors * sector_size)
    for idx, val in enumerate(fat):
        if val:
            struct.pack_into("<I", fat_bytes, idx * 4, val)
    for f in range(num_fats):
        off = part_off + (reserved_sectors + f * fat_sectors) * sector_size
        img[off:off + len(fat_bytes)] = fat_bytes

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(bytes(img))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    parser.add_argument("--kernel", type=Path, help="path to kernel.elf (default: <build-dir>/kernel.elf)")
    parser.add_argument("--dash", type=Path, help="optional DASH.ELF payload to include in ESP")
    parser.add_argument("--output", type=Path, help="output ESP image path (default: <build-dir>/xos-uefi-esp.img)")
    args = parser.parse_args()

    build_dir = args.build_dir.resolve()
    kernel_path = (args.kernel or (build_dir / "kernel.elf")).resolve()
    if not kernel_path.is_file():
        raise SystemExit(f"Kernel ELF not found: {kernel_path} (run 'make build' first)")

    efi_path = build_bootx64_efi(build_dir)
    kernel_bytes = kernel_path.read_bytes()
    files: dict[tuple[str, ...], bytes] = {
        ("EFI", "BOOT", "BOOTX64.EFI"): efi_path.read_bytes(),
        ("KERNEL.ELF",): kernel_bytes,
    }
    if args.dash is not None:
        files[("DASH.ELF",)] = args.dash.resolve().read_bytes()

    out_path = (args.output or (build_dir / "xos-uefi-esp.img")).resolve()
    build_fat32_esp_image(out_path, files)
    print(f"[uefi] built {efi_path} ({efi_path.stat().st_size} bytes)")
    print(f"[uefi] kernel sha256={hashlib.sha256(kernel_bytes).hexdigest()}")
    print(f"[uefi] esp image={out_path} ({out_path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
