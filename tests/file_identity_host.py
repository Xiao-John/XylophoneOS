# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Real file service/FatFs and libc/SDK integration over a private memory disk."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

repo_root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo_root / "scripts"))
from make_work_disk import make_image
from resource_capacity_manifest import resource_capacity_manifest_entry, write_resource_profile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from host_tools import IS_DARWIN, gc_sections_flags, nm_defined_args, nm_program, objcopy_program


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=repo_root / 'build/file_identity')
    parser.add_argument('--descriptor-capacity', type=int)
    parser.add_argument('--files-handle-capacity', type=int)
    parser.add_argument('--files-object-capacity', type=int)
    parser.add_argument('--service-only', action='store_true', help='test Files/FatFs without the libc fixture')
    args = parser.parse_args()
    options = {'files_handle_capacity': args.files_handle_capacity, 'files_object_capacity': args.files_object_capacity}
    policy = resource_capacity_manifest_entry(args.descriptor_capacity, **options)
    compiler = shutil.which("c++")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    profile_header = write_resource_profile(output / 'include', args.descriptor_capacity, **options)
    includes = ['-I' + str(output / 'include')] + ["-I" + str(repo_root / path) for path in (
        "src/user/include", "src/shared/include", "src/third_party/fatfs")]
    host_flags = [compiler, "-std=c++20", "-O1", "-ffunction-sections", "-fdata-sections", *includes]
    runtime_flags = [*host_flags, "-ffreestanding", "-fno-builtin", "-fno-exceptions",
                     "-I" + str(repo_root / "src/third_party/newlib/x86_64-elf/include")]
    commands = []
    logs = []

    def run(command):
        commands.append([str(part) for part in command])
        result = subprocess.run(command, capture_output=True, text=True)
        if result.stdout:
            logs.append(result.stdout)
            print(result.stdout, end="")
        if result.stderr:
            logs.append(result.stderr)
            print(result.stderr, end="", file=sys.stderr)
        (output / 'run.log').write_text(''.join(logs))
        result.check_returncode()
        return result

    with tempfile.TemporaryDirectory(prefix="xos_file_identity_") as temporary:
        image = Path(temporary) / "private.img"
        root_entries = 1024 if policy['file_objects_system'] > 256 else 512
        disk_image = make_image(16 * 1024 * 1024 + (root_entries - 512) * 32)
        struct.pack_into('<H', disk_image, 17, root_entries)
        image.write_bytes(disk_image)
        fatfs = output / "fatfs.o"
        unicode = output / "fatfs_unicode.o"
        elf = output / "elf.o"
        run([*host_flags, "-w", "-c", repo_root / "src/third_party/fatfs/ff.c", "-o", fatfs])
        run([*host_flags, "-c", repo_root / "src/user/services/fatfs_unicode.cpp", "-o", unicode])
        run([*host_flags, "-c", repo_root / "src/user/loader/elf.cpp", "-o", elf])
        service_test = output / "file_identity"
        run([*host_flags, repo_root / "tests/fixtures/file_semantics/file_identity.cpp", fatfs,
             unicode, elf, *gc_sections_flags(), "-o", service_test])
        run([service_test, image])

        if not args.service_only:
            runtime = output / "runtime.o"
            run([*runtime_flags, "-Dmalloc=xos_capacity_test_malloc", "-c", repo_root / "src/user/libc/newlib_syscalls.cpp", "-o", runtime])
            symbols = subprocess.check_output([nm_program(), *nm_defined_args(), runtime], text=True)
            mapping = output / "symbols.txt"
            renamed = []
            for line in symbols.splitlines():
                name = line.split()[0]
                prefix = "_" if IS_DARWIN and name.startswith("_") else ""
                base = name[len(prefix):]
                if re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", base) and not base.startswith("_Z"):
                    renamed.append(f"{name} {prefix}audit_{base}\n")
            mapping.write_text("".join(renamed))
            run([objcopy_program(), "--redefine-syms=" + str(mapping), runtime])
            service = output / "service.o"
            run([*host_flags, "-c", repo_root / "tests/fixtures/file_semantics/libc_service.cpp", "-o", service])
            libc_test = output / "libc_identity"
            sources = [repo_root / path for path in (
                "tests/fixtures/file_semantics/libc_identity.cpp", "src/user/sdk/file_client.cpp",
                "src/user/sdk/terminal_client.cpp", "src/user/sdk/text.cpp")]
            # Darwin requires an explicit undefined-symbol allowance even for
            # weak hooks. Keep the real native IPC fallback and reject all
            # other missing symbols at link time.
            weak_hooks = ["xos_console_read_hook", "xos_file_request_id", "xos_file_session_exchange",
                          "xos_file_session_exchange_until", "xos_file_session_lock",
                          "xos_file_session_lock_until", "xos_file_session_unlock"]
            weak_flags = ["-Wl,-U,_" + name for name in weak_hooks] if IS_DARWIN else []
            run([*runtime_flags, *sources, runtime, service, fatfs, unicode, elf,
                 *gc_sections_flags(), *weak_flags, "-o", libc_test])
            run([libc_test, image])

    paths = ["src/user/services/files.cpp", "src/user/libc/newlib_syscalls.cpp",
             "src/user/sdk/file_client.cpp", "src/user/include/xos/file_client.hpp",
             "src/user/include/xos/read_chunks.hpp", "src/shared/include/xos/file_abi.hpp",
             "src/third_party/fatfs/ff.c", "src/third_party/fatfs/ff.h", "src/third_party/fatfs/ffconf.h",
             "src/shared/include/xos/resource_capacity.h", "src/shared/include/xos/resource_profile.h",
             "scripts/resource_capacity_manifest.py", "src/user/include/xos/slot_array.hpp",
             "tests/fixtures/file_semantics/capacity_cases.hpp",
             "src/user/loader/elf.cpp", "src/user/include/xos/elf.hpp"]
    paths.extend(str(path.relative_to(repo_root)) for path in
                 sorted((repo_root / "tests/fixtures/file_semantics").glob("*.cpp")))
    report = {"status": "passed", "guest": "not_run_by_this_host_runner",
              "resource_capacity": policy, "resource_profile_sha256": hashlib.sha256(profile_header.read_bytes()).hexdigest(),
              "scope": ("production file service/FatFs; simulated kernel IPC transport" if args.service_only else
                        "production libc/SDK/file service/FatFs; simulated kernel IPC transport"),
              "commands": commands, "output": "".join(logs),
              "sources": {path: hashlib.sha256((repo_root / path).read_bytes()).hexdigest() for path in paths}}
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
