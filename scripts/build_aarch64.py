# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the freestanding AArch64 virt kernel, UEFI application and ESP."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

import aarch64_users as users
from build_uefi import build_fat32_esp_image, find_clang
from aarch64_cxx import TARGET, linker, verify as verify_sdk
from elf_to_efi import EM_AARCH64, convert_elf_to_efi, parse_elf64
from run_aarch64 import DEFAULT_BUILD, ESP_NAME

ROOT = Path(__file__).resolve().parents[1]
ARCH = "src/kernel/arch/aarch64"
UEFI = "src/boot/uefi"
KERNEL = [
    f"{ARCH}/entry.S", f"{ARCH}/vectors.S", f"{ARCH}/bootstrap.cpp", f"{ARCH}/exceptions.cpp",
    f"{ARCH}/cpu.cpp", "src/kernel/core/clock.cpp", "src/kernel/runtime/tasks.cpp",
    "src/kernel/platform/virt/interrupts.cpp", "src/kernel/platform/virt/pci.cpp",
    "src/kernel/platform/virt/rtc.cpp",
    "src/kernel/core/memory.cpp", "src/kernel/core/self_check.cpp",
    "src/kernel/core/cow1_self_check.cpp", f"{ARCH}/paging.cpp",
    "src/kernel/core/kernel_main.cpp", "src/kernel/core/boot_info.cpp",
    "src/kernel/platform/virt/boot.cpp", "src/kernel/platform/virt/pl011.cpp",
    "src/shared/runtime/memory.cpp",
]
LOADER = f"{UEFI}/efi_main.cpp"
KERNEL_LINK = f"{ARCH}/kernel.ld"
LOADER_LINK = f"{UEFI}/uefi_aarch64.ld"
COMMON = [
    "-std=c++20", "-O2", "-ffreestanding", "-nostdinc++", "-fno-builtin",
    "-fno-exceptions", "-fno-rtti", "-fno-stack-protector", "-fno-threadsafe-statics",
    "-fno-use-cxa-atexit", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
    "-fno-omit-frame-pointer", "-mgeneral-regs-only", "-mstrict-align",
    "-Wall", "-Wextra", "-Werror", "-mno-outline-atomics", "-Isrc/kernel/include", "-Isrc/kernel", "-Isrc/shared/include",
]
LINK = ["-nostdlib", "--no-undefined", "-z", "max-page-size=4096"]


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def tool_identity(command: list[str]) -> dict:
    path = shutil.which(command[0])
    if not path:
        raise SystemExit(f"Tool not found: {command[0]}")
    version = subprocess.check_output([*command, "--version"], text=True).splitlines()[0]
    return {"name": Path(path).name, "version": version, "sha256": sha256(Path(path))}


def input_hashes(clang: str) -> dict:
    # Ask the cross compiler for the active include closure, without including
    # a stale generated build_info.hpp or unrelated backends in the build ID.
    inputs = {KERNEL_LINK, LOADER_LINK, "scripts/build_aarch64.py", "scripts/build_uefi.py",
              "scripts/elf_to_efi.py", "scripts/run_aarch64.py"}
    inputs.update({"scripts/aarch64_users.py", *users.SDK_FILES.values(),
                   *users.headers().values()})
    for source in dict.fromkeys([*KERNEL, LOADER, *users.SOURCES]):
        flags = COMMON if source.endswith(".cpp") else []
        if source in users.SOURCES and source not in KERNEL:
            flags = users.flags(source)
        dependencies = subprocess.check_output(
            [clang, *TARGET, *flags, "-MM", "-MG", "-MT", "inputs", source],
            cwd=ROOT, text=True)
        for name in dependencies.replace("\\\n", " ").split()[1:]:
            if name not in ("build_info.hpp", "user_blobs.hpp", "user_images.hpp"):
                inputs.add(str((ROOT / name).resolve().relative_to(ROOT)))
    return {name: sha256(ROOT / name) for name in sorted(inputs)}


def check_image(path: Path) -> None:
    machine, entry, sections = parse_elf64(path.read_bytes())
    if machine != EM_AARCH64 or not entry:
        raise ValueError(f"unexpected target or entry in {path.name}")
    for section in sections:
        if section["size"] and section["name"].startswith(
                (".init_array", ".preinit_array", ".fini_array", ".tdata", ".tbss", ".ctors", ".dtors")):
            raise ValueError(f"unsupported runtime section {section['name']} in {path.name}")


def llvm_tool(clang: str, name: str) -> str:
    path = Path(clang).resolve().with_name(name)
    if path.is_file():
        return str(path)
    if found := shutil.which(name):
        return found
    raise SystemExit(f"Install {name} alongside Clang")


def build(output: Path, trusted_virtio: bool = False) -> None:
    clang = find_clang()
    ld = linker()
    ar, objcopy = (llvm_tool(clang, name) for name in ("llvm-ar", "llvm-objcopy"))
    tools = {"clang": tool_identity([clang]), "ld": tool_identity(ld),
             "ar": tool_identity([ar]), "objcopy": tool_identity([objcopy])}
    sources = input_hashes(clang)
    identity = {"arch": "aarch64", "platform": "virt", "firmware": "uefi",
                "stage": "native", "trusted_virtio": trusted_virtio, "tools": tools, "sources": sources}
    build_id = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:16]
    commands = []
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="arm_", dir=output) as folder:
        scratch = Path(folder)
        (scratch / "build_info.hpp").write_text(
            f'#define XOS_BUILD_ID "{build_id}"\n#define XOS_CAPACITY_PROBE 0\n#define XOS_COW_SELF_CHECK 1\n'
            f'#define XOS_BLOCK_VIRTIO_INSTANCE {17 if trusted_virtio else 0}u\n', encoding="ascii")

        def run(tool: list[str], *args) -> None:
            cmd = [*tool, *map(str, args)]
            commands.append([Path(cmd[0]).name, *[arg.replace(str(scratch), "$BUILD")
                             .replace(str(ROOT), "$ROOT") for arg in cmd[1:]]])
            subprocess.run(cmd, cwd=ROOT, check=True)

        user_images = users.build(scratch, clang, TARGET, ld, ar, objcopy, run, build_id)
        objects = []
        for source in KERNEL:
            obj = scratch / (source.replace("/", "_") + ".o")
            flags = [*COMMON, "-fno-pic", "-fno-pie", "-Wshadow", "-Wconversion",
                     "-I", scratch] if source.endswith(".cpp") else []
            # Clang gives the last matching prefix priority. Generated headers
            # must have the same DWARF directory inside and outside the tree.
            run([clang], *TARGET, *flags, "-g", "-gdwarf-4", f"-ffile-prefix-map={ROOT}=.",
                f"-ffile-prefix-map={scratch}=./generated", "-c", source, "-o", obj)
            objects.append(obj)
        kernel = scratch / "kernel.elf"
        run(ld, *LINK, "-T", KERNEL_LINK, *objects, "-o", kernel)
        check_image(kernel)

        loader = scratch / "bootaa64.elf"
        efi = scratch / "BOOTAA64.EFI"
        run([clang], *TARGET, *COMMON, "-fPIC", "-fvisibility=hidden", "-fshort-wchar",
            "-c", LOADER, "-o", scratch / "efi_main.o")
        # Keep RELATIVE addends in their slots for the PE DIR64 fixups.
        run(ld, *LINK, "-shared", "-Bsymbolic", "--apply-dynamic-relocs", "-T", LOADER_LINK,
            scratch / "efi_main.o", "-o", loader)
        check_image(loader)
        convert_elf_to_efi(loader, efi)
        esp = scratch / ESP_NAME
        build_fat32_esp_image(esp, {("EFI", "BOOT", efi.name): efi.read_bytes(),
                                    ("KERNEL.ELF",): kernel.read_bytes()})
        if sources != input_hashes(clang):
            raise RuntimeError("AArch64 inputs changed during build")
        sdk = scratch / "sdk"
        files = (kernel, loader, efi, esp, *sorted(scratch.glob("user_*.elf")))
        artifacts = {p.relative_to(scratch).as_posix(): {"bytes": p.stat().st_size, "sha256": sha256(p)} for p in (*files, sdk / "manifest.json")}
        manifest = scratch / "manifest.json"
        manifest.write_text(json.dumps(dict(identity, build_id=build_id, commands=commands,
                                            artifacts=artifacts, user_images=user_images), indent=2, sort_keys=True) + "\n")
        previous = output / "sdk"
        if previous.exists() or previous.is_symlink():
            if previous.is_symlink() or not (previous / "manifest.json").is_file():
                raise ValueError("expected an existing managed native SDK")
            # Never discard a locally modified file during an SDK refresh.
            verify_sdk(previous)
            previous.replace(scratch / "old_sdk")
        sdk.replace(previous)
        for path in (*files, manifest):
            path.replace(output / path.name)
    print(f"[aarch64] build={build_id} esp={output / ESP_NAME}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    parser.add_argument("--trusted-virtio", action="store_true",
                        help="enable the sealed, unisolated Files DMA profile at PCI 00:02.0")
    args = parser.parse_args()
    output = args.build_dir.resolve()
    if output in (ROOT, ROOT / "build"):
        parser.error("use a dedicated AArch64 output directory")
    build(output, args.trusted_virtio)


if __name__ == "__main__":
    main()
