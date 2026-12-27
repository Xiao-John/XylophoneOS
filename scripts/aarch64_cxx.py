#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compile an XOS AArch64 static C++ executable using this relocatable SDK."""

import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

# This module travels with the SDK. The builder and the relocated driver
# agree on one set of ABI and freestanding tool options.
TARGET = ["--target=aarch64-none-elf", "-march=armv8-a"]
CXX_FLAGS = [
    "-std=c++20", "-Os", "-ffreestanding", "-nostdinc++", "-fno-builtin", "-fno-exceptions",
    "-fno-rtti", "-fno-stack-protector", "-fno-threadsafe-statics", "-fno-use-cxa-atexit",
    "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-fno-pie", "-fno-pic",
    "-mstrict-align", "-mno-outline-atomics", "-ffunction-sections", "-fdata-sections",
    "-ftls-model=local-exec", "-Wall", "-Wextra", "-Werror", "-DXOS_FREESTANDING_NATIVE=1",
]
LINK = ["-nostdlib", "-static", "--no-undefined", "--gc-sections", "-z", "max-page-size=4096",
        "-z", "noexecstack", "--build-id=none", "--strip-all"]


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify(sdk):
    sdk = sdk.resolve(strict=True)
    if (sdk / "manifest.json").is_symlink():
        raise ValueError("expected a local SDK manifest")
    manifest = json.loads((sdk / "manifest.json").read_text())
    if (not isinstance(manifest, dict) or manifest.get("version") != 1 or manifest.get("machine") != 183 or
            manifest.get("target") != "aarch64-none-elf" or manifest.get("profile") != "xos-native-static"):
        raise ValueError("expected an XOS AArch64 native SDK")
    if (not isinstance(manifest.get("build_id"), str) or not re.fullmatch(r"[0-9a-f]{16}", manifest["build_id"]) or
            manifest.get("page_size") != 4096 or manifest.get("svc") != 0 or
            manifest.get("number") != "x8" or manifest.get("arguments") != ["x0", "x1", "x2"] or
            manifest.get("result") != "x0" or manifest.get("tls") != "tpidr_el0-variant-i"):
        raise ValueError("unexpected AArch64 ABI profile")
    if manifest.get("compile") != [*TARGET, *CXX_FLAGS] or manifest.get("link") != LINK:
        raise ValueError("unexpected AArch64 compile or link options")
    files = manifest.get("files")
    expected = {"user.ld", "xos_cxx.py", "crt0.o", "lib/libxos.a", "lib/libxos_loader.a",
                "include/xos/sdk.hpp", "include/xos/thread_core.hpp", "include/xos/vm.hpp",
                "LICENSE", "NOTICE", "licenses/mit_legacy.txt", "licenses/apache_2_0_legacy.txt"}
    if not isinstance(files, dict) or not expected <= files.keys():
        raise ValueError("incomplete native SDK")
    actual = set()
    for member in sdk.rglob("*"):
        if member.is_symlink():
            raise ValueError(f"unexpected SDK symlink: {member.name}")
        if member.is_dir():
            if not any(name.startswith(member.relative_to(sdk).as_posix() + "/") for name in files):
                raise ValueError("unexpected SDK directory")
            continue
        if not member.is_file():
            raise ValueError("unexpected SDK file type")
        if member != sdk / "manifest.json":
            actual.add(member.relative_to(sdk).as_posix())
    if actual != set(files):
        raise ValueError("unexpected SDK inventory")
    for name, digest in files.items():
        path = sdk / name
        if (path.is_symlink() or not path.resolve().is_relative_to(sdk) or
                not path.is_file() or sha256(path) != digest):
            raise ValueError(f"SDK file mismatch: {name}")
    return manifest


def find_tool(variable, names):
    if os.environ.get(variable):
        return os.environ[variable]
    for name in names:
        if path := shutil.which(name):
            return path
    return None


def compiler():
    clang = find_tool("CLANG", ("/opt/homebrew/opt/llvm/bin/clang", "/usr/local/opt/llvm/bin/clang", "clang"))
    if not clang:
        raise ValueError("install Clang or set CLANG")
    return clang


def linker():
    ld = find_tool("AARCH64_LD", ("ld.lld", "/opt/homebrew/opt/lld/bin/ld.lld", "/usr/local/opt/lld/bin/ld.lld"))
    if ld:
        return [ld]
    if shutil.which("rustc"):
        sysroot = subprocess.check_output(["rustc", "--print", "sysroot"], text=True).strip()
        version = subprocess.check_output(["rustc", "-vV"], text=True)
        host = next(line.split()[1] for line in version.splitlines() if line.startswith("host: "))
        lld = Path(sysroot) / "lib/rustlib" / host / "bin/rust-lld"
        if lld.is_file():
            return [str(lld), "-flavor", "gnu"]
    raise ValueError("install LLVM LLD or set AARCH64_LD to ld.lld")


def build(sdk, sources, output):
    profile = verify(sdk)
    sources = [source.resolve(strict=True) for source in sources]
    if (output.is_symlink() or output.resolve() in sources or
            output.resolve().is_relative_to(sdk) or any(not src.is_file() for src in sources)):
        raise ValueError("choose a separate executable outside the SDK and regular input files")
    clang, ld = compiler(), linker()
    with tempfile.TemporaryDirectory(prefix=".xos_cxx_", dir=output.parent) as folder:
        stage = Path(folder)
        objects = []
        for index, source in enumerate(sources):
            obj = stage / f"app_{index}.o"
            subprocess.run([clang, *profile["compile"], "-I", sdk / "include", "-x", "c++",
                            "-c", source, "-o", obj], check=True)
            objects.append(obj)
        program = stage / "program.elf"
        subprocess.run([*ld, *profile["link"], "-T", sdk / "user.ld", sdk / "crt0.o", *objects,
                        "--start-group", sdk / "lib/libxos.a", sdk / "lib/libxos_loader.a",
                        "--end-group", "-o", program], check=True)
        with program.open("rb") as stream:
            header = stream.read(64)
        if (header[:7] != b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HHI", header, 16) != (2, 183, 1)):
            raise ValueError("linker did not produce a native AArch64 ELF64 executable")
        program.replace(output)
    print(f"[xos-cxx] build={profile['build_id']} output={output.name} sha256={sha256(output)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument("--verify", action="store_true", help="check the installed SDK inventory and ABI")
    parser.add_argument("sources", type=Path, nargs="*")
    parser.add_argument("-o", "--output", type=Path)
    args = parser.parse_args()
    try:
        if args.verify:
            if args.sources or args.output:
                parser.error("--verify takes no source or output")
            profile = verify(args.sdk)
            print(f"[xos-cxx] verified build={profile['build_id']} files={len(profile['files'])}")
            return
        if not args.sources or not args.output:
            parser.error("provide at least one C++ source and -o OUTPUT")
        build(args.sdk.resolve(), args.sources, args.output)
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
