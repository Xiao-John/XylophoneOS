# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the freestanding AArch64 virt kernel, UEFI application and ESP."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from build_uefi import build_fat32_esp_image, find_clang
from elf_to_efi import EM_AARCH64, convert_elf_to_efi, parse_elf64
from run_aarch64 import DEFAULT_BUILD, ESP_NAME

ROOT = Path(__file__).resolve().parents[1]
ARCH = "src/kernel/arch/aarch64"
UEFI = "src/boot/uefi"
KERNEL = [
    f"{ARCH}/entry.S", f"{ARCH}/vectors.S", f"{ARCH}/bootstrap.cpp", f"{ARCH}/exceptions.cpp",
    "src/kernel/core/memory.cpp", "src/kernel/core/self_check.cpp",
    "src/kernel/core/cow1_self_check.cpp", f"{ARCH}/paging.cpp",
    "src/kernel/core/kernel_main.cpp", "src/kernel/core/boot_info.cpp",
    "src/kernel/platform/virt/boot.cpp", "src/kernel/platform/virt/pl011.cpp",
    "src/shared/runtime/memory.cpp",
]
LOADER = f"{UEFI}/efi_main.cpp"
KERNEL_LINK = f"{ARCH}/kernel.ld"
LOADER_LINK = f"{UEFI}/uefi_aarch64.ld"
TARGET = ["--target=aarch64-none-elf", "-march=armv8-a"]
COMMON = [
    "-std=c++20", "-O2", "-ffreestanding", "-nostdinc++", "-fno-builtin",
    "-fno-exceptions", "-fno-rtti", "-fno-stack-protector", "-fno-threadsafe-statics",
    "-fno-use-cxa-atexit", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
    "-fno-omit-frame-pointer", "-mgeneral-regs-only", "-mstrict-align",
    "-Wall", "-Wextra", "-Werror", "-Isrc/kernel/include", "-Isrc/shared/include",
]
LINK = ["-nostdlib", "--no-undefined", "-z", "max-page-size=4096"]


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def linker() -> list[str]:
    if "AARCH64_LD" in os.environ:
        return [os.environ["AARCH64_LD"]]
    for name in ("ld.lld", "/opt/homebrew/opt/lld/bin/ld.lld", "/usr/local/opt/lld/bin/ld.lld"):
        if path := shutil.which(name):
            return [path]
    # A Rust host toolchain may already supply LLVM's multi-flavour LLD.
    if shutil.which("rustc"):
        sysroot = subprocess.check_output(["rustc", "--print", "sysroot"], text=True).strip()
        version = subprocess.check_output(["rustc", "-vV"], text=True)
        host = next(line.split()[1] for line in version.splitlines() if line.startswith("host: "))
        lld = Path(sysroot) / "lib/rustlib" / host / "bin/rust-lld"
        if lld.is_file():
            return [str(lld), "-flavor", "gnu"]
    raise SystemExit("Install LLVM LLD or set AARCH64_LD to ld.lld")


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
    for source in [*KERNEL, LOADER]:
        flags = COMMON if source.endswith(".cpp") else []
        dependencies = subprocess.check_output(
            [clang, *TARGET, *flags, "-MM", "-MG", "-MT", "inputs", source],
            cwd=ROOT, text=True)
        for name in dependencies.replace("\\\n", " ").split()[1:]:
            if name != "build_info.hpp":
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


def build(output: Path) -> None:
    clang = find_clang()
    ld = linker()
    tools = {"clang": tool_identity([clang]), "ld": tool_identity(ld)}
    sources = input_hashes(clang)
    identity = {"arch": "aarch64", "platform": "virt", "firmware": "uefi",
                "stage": "A1", "tools": tools, "sources": sources}
    build_id = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:16]
    commands = []
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="arm_", dir=output) as folder:
        scratch = Path(folder)
        (scratch / "build_info.hpp").write_text(
            f'#define XOS_BUILD_ID "{build_id}"\n#define XOS_CAPACITY_PROBE 0\n#define XOS_COW_SELF_CHECK 1\n', encoding="ascii")

        def run(tool: list[str], *args) -> None:
            cmd = [*tool, *map(str, args)]
            commands.append([Path(cmd[0]).name, *[arg.replace(str(scratch), "$BUILD")
                             .replace(str(ROOT), "$ROOT") for arg in cmd[1:]]])
            subprocess.run(cmd, cwd=ROOT, check=True)

        objects = []
        for source in KERNEL:
            obj = scratch / (source.replace("/", "_") + ".o")
            flags = [*COMMON, "-fno-pic", "-fno-pie", "-Wshadow", "-Wconversion",
                     "-I", scratch] if source.endswith(".cpp") else []
            run([clang], *TARGET, *flags, "-g", "-gdwarf-4", f"-ffile-prefix-map={ROOT}=.",
                "-c", source, "-o", obj)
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
        files = (kernel, loader, efi, esp)
        artifacts = {p.name: {"bytes": p.stat().st_size, "sha256": sha256(p)} for p in files}
        manifest = scratch / "manifest.json"
        manifest.write_text(json.dumps(dict(identity, build_id=build_id, commands=commands,
                                            artifacts=artifacts), indent=2, sort_keys=True) + "\n")
        for path in (*files, manifest):
            path.replace(output / path.name)
    print(f"[aarch64] build={build_id} esp={output / ESP_NAME}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD)
    args = parser.parse_args()
    output = args.build_dir.resolve()
    if output in (ROOT, ROOT / "build"):
        parser.error("use a dedicated AArch64 output directory")
    build(output)


if __name__ == "__main__":
    main()
