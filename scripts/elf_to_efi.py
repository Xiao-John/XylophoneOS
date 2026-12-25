# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Convert a freestanding PIC/PIE ELF64 binary into a PE32+ EFI_APPLICATION."""

import argparse
from pathlib import Path
import struct
import sys

ELF_MAGIC = b"\x7fELF"
EM_X86_64 = 62
EM_AARCH64 = 183
PE_MACHINE = {
    EM_X86_64: 0x8664,
    EM_AARCH64: 0xAA64,
}
R_RELATIVE = {
    EM_X86_64: 8,    # R_X86_64_RELATIVE
    EM_AARCH64: 1027,  # R_AARCH64_RELATIVE
}

SHT_NOBITS = 8
SHT_RELA = 4
SHF_WRITE = 1
SHF_ALLOC = 2
SHF_EXECINSTR = 4

SECTION_ALIGNMENT = 0x1000
FILE_ALIGNMENT = 0x200
IMAGE_SUBSYSTEM_EFI_APPLICATION = 10
IMAGE_REL_BASED_DIR64 = 10


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def parse_elf64(data: bytes):
    if len(data) < 64 or data[:4] != ELF_MAGIC or data[4] != 2 or data[5] != 1:
        raise ValueError("Input must be a 64-bit little-endian ELF")
    (e_type, e_machine, e_version, e_entry, e_phoff, e_shoff, e_flags,
     e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx) = struct.unpack_from(
        "<HHIQQQIHHHHHH", data, 16
    )
    if e_machine not in PE_MACHINE:
        raise ValueError(f"Unsupported ELF machine: {e_machine}")
    if e_shoff == 0 or e_shnum == 0:
        raise ValueError("ELF has no section headers")

    sections = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        (sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size,
         sh_link, sh_info, sh_addralign, sh_entsize) = struct.unpack_from("<IIQQQQIIQQ", data, off)
        sections.append({
            "name_off": sh_name, "type": sh_type, "flags": sh_flags,
            "addr": sh_addr, "offset": sh_offset, "size": sh_size,
            "entsize": sh_entsize,
        })
    shstr = sections[e_shstrndx]
    strtab = data[shstr["offset"]:shstr["offset"] + shstr["size"]]
    for s in sections:
        end = strtab.find(b"\x00", s["name_off"])
        s["name"] = strtab[s["name_off"]:end].decode("ascii", errors="replace")
    return e_machine, e_entry, sections


def build_reloc_section(reloc_rvas: list[int]) -> bytes:
    if not reloc_rvas:
        # Emit a minimal valid empty base relocation block (1 dummy absolute entry)
        return struct.pack("<IIHH", 0, 12, 0, 0)
    by_page: dict[int, list[int]] = {}
    for rva in sorted(set(reloc_rvas)):
        page = rva & ~0xFFF
        by_page.setdefault(page, []).append(rva & 0xFFF)
    out = bytearray()
    for page, offsets in sorted(by_page.items()):
        entries = [(IMAGE_REL_BASED_DIR64 << 12) | off for off in offsets]
        if len(entries) % 2 == 1:
            entries.append(0)  # IMAGE_REL_BASED_ABSOLUTE padding for 4-byte block alignment
        block_size = 8 + 2 * len(entries)
        out += struct.pack("<II", page, block_size)
        for entry in entries:
            out += struct.pack("<H", entry)
    return bytes(out)


def convert_elf_to_efi(elf_path: Path, efi_path: Path) -> None:
    data = elf_path.read_bytes()
    e_machine, e_entry, sections = parse_elf64(data)

    # Collect loadable sections (.text, .rodata, .data, .bss)
    load_sections = []
    reloc_rvas = []
    expected_rel = R_RELATIVE[e_machine]

    for s in sections:
        if s["type"] == SHT_RELA and s["name"].startswith(".rela"):
            entsize = s["entsize"] or 24
            for off in range(s["offset"], s["offset"] + s["size"], entsize):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", data, off)
                r_type = r_info & 0xFFFFFFFF
                if r_type == 0:
                    continue
                if r_type != expected_rel:
                    raise ValueError(f"Unsupported relocation type {r_type} at RVA {r_offset:#x}")
                reloc_rvas.append(r_offset)
        elif (s["flags"] & SHF_ALLOC) and s["name"] in (".text", ".rodata", ".data", ".bss"):
            if s["size"] == 0:
                continue
            if s["addr"] < SECTION_ALIGNMENT or (s["addr"] % SECTION_ALIGNMENT) != 0:
                raise ValueError(f"Section {s['name']} RVA {s['addr']:#x} must be 4KiB aligned >= 0x1000")
            raw = b"" if s["type"] == SHT_NOBITS else data[s["offset"]:s["offset"] + s["size"]]
            load_sections.append((s["name"], s["addr"], s["size"], s["flags"], raw))

    if not load_sections:
        raise ValueError("No loadable sections found in ELF")
    load_sections.sort(key=lambda item: item[1])

    # Place .reloc right after the last loadable section
    last_name, last_rva, last_vsize, _, _ = load_sections[-1]
    reloc_rva = align_up(last_rva + last_vsize, SECTION_ALIGNMENT)
    reloc_raw = build_reloc_section(reloc_rvas)

    pe_sections = []
    for name, rva, vsize, flags, raw in load_sections:
        chars = 0
        if flags & SHF_EXECINSTR:
            chars |= 0x00000020 | 0x20000000 | 0x40000000  # CODE | EXECUTE | READ
        elif flags & SHF_WRITE:
            chars |= (0x00000080 if not raw else 0x00000040) | 0x40000000 | 0x80000000  # DATA | R | W
        else:
            chars |= 0x00000040 | 0x40000000  # INITIALIZED_DATA | READ
        pe_sections.append({
            "name": name.encode("ascii")[:8].ljust(8, b"\x00"),
            "vsize": vsize,
            "rva": rva,
            "raw": raw,
            "chars": chars,
        })
    pe_sections.append({
        "name": b".reloc\x00\x00",
        "vsize": len(reloc_raw),
        "rva": reloc_rva,
        "raw": reloc_raw,
        "chars": 0x02000000 | 0x00000040 | 0x40000000,  # DISCARDABLE | INITIALIZED_DATA | READ
    })

    dos_stub_size = 0x80
    pe_sig_size = 4
    coff_header_size = 20
    opt_header_size = 240  # PE32+ with 16 data directories
    sec_headers_size = 40 * len(pe_sections)
    size_of_headers = align_up(
        dos_stub_size + pe_sig_size + coff_header_size + opt_header_size + sec_headers_size,
        FILE_ALIGNMENT,
    )

    file_cursor = size_of_headers
    for sec in pe_sections:
        if sec["raw"]:
            sec["raw_size"] = align_up(len(sec["raw"]), FILE_ALIGNMENT)
            sec["raw_ptr"] = file_cursor
            file_cursor += sec["raw_size"]
        else:
            sec["raw_size"] = 0
            sec["raw_ptr"] = 0

    size_of_image = align_up(reloc_rva + len(reloc_raw), SECTION_ALIGNMENT)
    text_sec = next(s for s in pe_sections if s["name"].startswith(b".text"))

    # DOS Header
    dos = bytearray(dos_stub_size)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, dos_stub_size)

    # COFF File Header
    coff = struct.pack(
        "<HHIIIHH",
        PE_MACHINE[e_machine],
        len(pe_sections),
        0,  # TimeDateStamp (deterministic)
        0,  # PointerToSymbolTable
        0,  # NumberOfSymbols
        opt_header_size,
        0x0222 if not reloc_rvas else 0x0022,  # EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE
    )

    # Optional Header (PE32+)
    opt_std = struct.pack(
        "<HBBIIIII",
        0x020B,             # Magic: PE32+
        0, 0,               # LinkerVersion
        text_sec["raw_size"],
        0, 0,               # SizeOfInitializedData / UninitializedData
        e_entry,            # AddressOfEntryPoint
        text_sec["rva"],    # BaseOfCode
    )
    opt_win = struct.pack(
        "<QIIHHHHHHIIIIHHQQQQII",
        0,                  # ImageBase (relocatable)
        SECTION_ALIGNMENT,
        FILE_ALIGNMENT,
        0, 0, 0, 0, 0, 0,   # OS / Image / Subsystem versions
        0,                  # Win32VersionValue
        size_of_image,
        size_of_headers,
        0,                  # CheckSum
        IMAGE_SUBSYSTEM_EFI_APPLICATION,
        0,                  # DllCharacteristics
        0, 0, 0, 0,         # Stack/Heap sizes
        0,                  # LoaderFlags
        16,                 # NumberOfRvaAndSizes
    )
    data_dirs = bytearray(16 * 8)
    # Data Directory 5: Base Relocation Table
    struct.pack_into("<II", data_dirs, 5 * 8, reloc_rva, len(reloc_raw))

    sec_table = bytearray()
    for sec in pe_sections:
        sec_table += struct.pack(
            "<8sIIIIIIHHI",
            sec["name"],
            sec["vsize"],
            sec["rva"],
            sec["raw_size"],
            sec["raw_ptr"],
            0, 0, 0, 0,
            sec["chars"],
        )

    header_bytes = bytes(dos) + b"PE\x00\x00" + coff + opt_std + opt_win + bytes(data_dirs) + bytes(sec_table)
    if len(header_bytes) > size_of_headers:
        raise ValueError("PE headers exceeded SizeOfHeaders")

    out = bytearray(header_bytes.ljust(size_of_headers, b"\x00"))
    for sec in pe_sections:
        if sec["raw"]:
            assert len(out) == sec["raw_ptr"]
            out += sec["raw"].ljust(sec["raw_size"], b"\x00")

    efi_path.parent.mkdir(parents=True, exist_ok=True)
    efi_path.write_bytes(bytes(out))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("efi", type=Path)
    args = parser.parse_args()
    convert_elf_to_efi(args.elf, args.efi)


if __name__ == "__main__":
    main()
