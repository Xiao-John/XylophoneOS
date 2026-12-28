# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Cross-build the freestanding native SDK, bootstrap programs and boot catalog."""

import hashlib
import json
from pathlib import Path
import shutil
import struct

from aarch64_cxx import CXX_FLAGS, LINK

ROOT = Path(__file__).resolve().parents[1]
ARCH = "src/user/arch/aarch64"
START = f"{ARCH}/start.S"
DEMO = f"{ARCH}/demo.S"
LINK_SCRIPT = f"{ARCH}/user.ld"
SDK_FILES = {"user.ld": LINK_SCRIPT, "xos_cxx.py": "scripts/aarch64_cxx.py",
             "LICENSE": "LICENSE", "NOTICE": "NOTICE",
             "licenses/mit_legacy.txt": "licenses/mit_legacy.txt",
             "licenses/apache_2_0_legacy.txt": "licenses/apache_2_0_legacy.txt"}
SDK = [
    f"{ARCH}/syscall.cpp", f"{ARCH}/crt.cpp", f"{ARCH}/thread_core.cpp", "src/shared/runtime/memory.cpp",
    *[f"src/user/sdk/{name}.cpp" for name in
      ("text", "file_client", "terminal_client", "launch_control", "mixed_wait", "file_page_cache")],
]
LOADER = [f"{ARCH}/tls.cpp", *[f"src/user/loader/{name}.cpp" for name in
          ("elf", "load", "elf_cases", "command")]]
PROGRAMS = {
    "supervisor": ["src/user/programs/supervisor.cpp", "src/user/services/file_ui.cpp",
                   "src/user/services/terminal_control.cpp", "src/user/services/shell_terminal.cpp"],
    "files": ["src/user/services/files.cpp", "src/third_party/fatfs/ff.c",
              *[f"src/user/services/{name}.cpp" for name in ("fatfs_diskio", "fatfs_unicode", "block_backend")],
              "src/user/drivers/virtio_block.cpp", "src/user/drivers/virtio_block_native.cpp"],
    "console": ["src/user/drivers/pl011.cpp"],
    "fault": ["src/user/programs/fault.cpp", f"{ARCH}/fault_test.cpp"],
    "ipc_probe": ["src/user/programs/ipc_endpoint_probe.cpp"],
    **{name: [f"src/user/programs/{name}.cpp"] for name in ("hello", "demo", "echo", "slow", "spin")},
}
BOOTSTRAP = ("supervisor", "files", "console")
BLOBS = ("heartbeat", "spinner", "receiver", "sender", "probe", "quitter")
INCLUDES = [f"-I{ARCH}/include", "-Isrc/user/include", "-Isrc/shared/include", "-Isrc/third_party/fatfs"]


def programs(platform):
    if platform == "apple_vz":
        return dict(PROGRAMS, console=["src/user/drivers/virtio_console.cpp"],
                    xew_agent=["src/user/services/xew_agent.cpp", "src/user/services/xew_execution.cpp",
                               "src/user/drivers/virtio_socket.cpp"])
    return PROGRAMS


def sources(platform):
    return [START, DEMO, *SDK, *LOADER, *[name for group in programs(platform).values() for name in group]]


def headers():
    result = {}
    for folder in ("src/shared/include/xos", "src/user/include/xos"):
        for path in sorted((ROOT / folder).iterdir()):
            if path.suffix in (".h", ".hpp"):
                result["xos/" + path.name] = path.relative_to(ROOT).as_posix()
    result["string.h"] = f"{ARCH}/include/string.h"
    return result


def flags(source, platform="virt"):
    if source.endswith(".S"):
        return []
    # Files uses the same user-space driver on both profiles. Without a kernel
    # grant its geometry query reports no device and cannot access another disk.
    return [*CXX_FLAGS, *INCLUDES, "-DXOS_BLOCK_VIRTIO_BACKEND=1",
            *(["-DXOS_HOST_AGENT=1"] if platform == "apple_vz" and source in PROGRAMS["supervisor"] else []),
            *(["-DXOS_VZ_BLOCK_RECHECKS=8"] if platform == "apple_vz" and
              source == "src/user/drivers/virtio_block.cpp" else []),
            *(["-x", "c++", "-w"] if source.endswith(".c") else [])]


def segments(data):
    if len(data) < 64 or data[:7] != b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HHI", data, 16) != (2, 183, 1):
        raise ValueError("expected a little-endian AArch64 executable")
    entry, phoff = struct.unpack_from("<QQ", data, 24)
    size, stride, count = struct.unpack_from("<HHH", data, 52)
    if (size != 64 or stride != 56 or not 1 <= count <= 32 or phoff < 64 or phoff % 8 or
            phoff + stride * count > len(data) or entry % 4):
        raise ValueError("invalid native image header")
    loads = []
    for pos in range(phoff, phoff + count * stride, stride):
        kind, rights, offset, va, _, files, memory, alignment = struct.unpack_from("<II6Q", data, pos)
        if kind not in (0, 1, 7, 0x6474e551):
            raise ValueError("unsupported program header")
        if kind == 0x6474e551 and rights & 1:
            raise ValueError("executable bootstrap stack")
        if kind == 7 and (memory or files):
            raise ValueError("bootstrap images require TLS-free startup")
        if kind != 1:
            continue
        if (files > memory or offset + files > len(data) or rights not in (4, 5, 6) or
                va < 0x40000000 or va + memory > 0x7ffdb000 or va % 4096 != offset % 4096 or
                alignment != 4096 or len(loads) >= 8 or (va < 0x70000000 and va + memory > 0x5fe00000)):
            raise ValueError("invalid bootstrap segment")
        if not memory:
            continue
        if any((va & ~4095) < a + m and (a & ~4095) < va + memory for a, _, _, m, _ in loads):
            raise ValueError("overlapping bootstrap segments")
        loads.append((va, offset, files, memory, rights))
        if sum(((a & 4095) + m + 4095) // 4096 for a, _, _, m, _ in loads) > 65536 - 36:
            raise ValueError("bootstrap program exceeds the process page budget")
    if not any(rights == 5 and va <= entry < va + files for va, _, files, _, rights in loads):
        raise ValueError("missing executable entry")
    return entry, loads


def emit_bytes(name, data):
    return f"inline constexpr u8 {name}[] = {{" + ",".join(map(str, data)) + "};"


def build(scratch, clang, target, ld, ar, objcopy, run, build_id, platform="virt"):
    sdk = scratch / "sdk"
    (sdk / "lib").mkdir(parents=True)
    (sdk / "include/xos").mkdir(parents=True)
    for name, source in headers().items():
        shutil.copyfile(ROOT / source, sdk / "include" / name)
    for name, source in SDK_FILES.items():
        (sdk / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / source, sdk / name)

    def compile_source(source, dest=None):
        obj = dest or scratch / (source.replace("/", "_") + ".o")
        identity = [f'-DXEW_BUILD_ID="{build_id}"'] if source == "src/user/services/xew_agent.cpp" else []
        run([clang], *target, *flags(source, platform), *identity, f"-ffile-prefix-map={ROOT}=.", "-c", source, "-o", obj)
        return obj

    crt = compile_source(START, sdk / "crt0.o")
    libs = []
    for name, sources in (("xos", SDK), ("xos_loader", LOADER)):
        archive = sdk / f"lib/lib{name}.a"
        run([ar], "rcsD", archive, *[compile_source(src) for src in sources])
        libs.append(archive)
    profile = {"version": 1, "target": "aarch64-none-elf", "profile": "xos-native-static",
               "build_id": build_id, "machine": 183, "page_size": 4096, "svc": 0,
               "number": "x8", "arguments": ["x0", "x1", "x2"], "result": "x0",
               "tls": "tpidr_el0-variant-i", "compile": [*target, *CXX_FLAGS], "link": LINK,
               "files": {str(p.relative_to(sdk)): hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in sorted(sdk.rglob("*")) if p.is_file()}}
    (sdk / "manifest.json").write_text(json.dumps(profile, sort_keys=True, indent=2) + "\n")

    demo = compile_source(DEMO)
    blobs = ["#pragma once", "#include <xos/types.hpp>", "namespace xos::user_blobs {"]
    for name in BLOBS:
        raw = scratch / f"{name}.bin"
        run([objcopy], "-O", "binary", "--only-section", ".text." + name, demo, raw)
        if not 0 < raw.stat().st_size <= 32768:
            raise ValueError("invalid native bootstrap blob")
        blobs += [emit_bytes(name, raw.read_bytes()), f"inline constexpr u32 {name}_size = sizeof({name});"]
    (scratch / "user_blobs.hpp").write_text("\n".join([*blobs, "}"]) + "\n")

    header = ["#pragma once", "#include <xos/types.hpp>", "namespace xos::user_images {",
              "struct segment { u64 address, offset, files, memory; u32 permissions; };",
              "struct module { const char* name; const u8* bytes; u64 size; };"]
    catalog, metadata = [], {}
    for name, sources in programs(platform).items():
        elf = scratch / f"user_{name}.elf"
        run(ld, *LINK, "-T", sdk / "user.ld", crt, *[compile_source(src) for src in sources],
            "--start-group", *libs, "--end-group", "-o", elf)
        data = elf.read_bytes()
        entry, loads = segments(data)
        metadata[name] = {"entry": entry, "segments": loads, "sha256": hashlib.sha256(data).hexdigest(),
                          "bytes": len(data)}
        header.append(emit_bytes(name, data))
        if name in BOOTSTRAP or name == "xew_agent":
            suffix = "" if name == "supervisor" else "_" + name
            header.append(f"inline constexpr segment bootstrap_segments{suffix}[] = {{")
            header.extend("{" + ",".join(map(str, segment)) + "}," for segment in loads)
            header += ["};", f"inline constexpr u64 bootstrap_entry{suffix} = {entry};"]
        else:
            catalog.append(name)
    for name in ("bad_magic", "bad_interp", "bad_overflow", "wrong_isa"):
        data = bytearray((scratch / "user_demo.elf").read_bytes())
        phoff, = struct.unpack_from("<Q", data, 32)
        if name == "bad_magic":
            data[0] = 0
        elif name == "bad_interp":
            struct.pack_into("<I", data, phoff, 3)
        elif name == "bad_overflow":
            struct.pack_into("<Q", data, phoff + 8, 0xffffffffffffffff)
        else:
            struct.pack_into("<H", data, 18, 62)
        header.append(emit_bytes(name, data))
        catalog.append(name)
    header.append("inline constexpr module catalog[] = {")
    header.extend(f'{{"{name}", {name}, sizeof({name})}},' for name in catalog)
    (scratch / "user_images.hpp").write_text("\n".join([*header, "};", "}"]) + "\n")
    return metadata
