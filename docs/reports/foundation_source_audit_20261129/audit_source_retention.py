#!/usr/bin/env python3
"""Compare selected production inputs to their qualified or reviewed Git snapshots."""
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
OUT = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('frozen_evidence', OUT / 'audit_frozen_evidence.py')
frozen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(frozen)

GROUPS = [
    ('F01', '7a109538', [
        'src/boot/x86/memory_map.inc', 'src/boot/x86/kernel_loader.asm',
        'src/boot/x86/kernel_loader_iso.asm', 'src/kernel/core/memory.cpp']),
    ('F02', '318b155780a3cd0c72030695b18422ad3c94c248', [
        'src/boot/x86/boot_sector_disk.asm', 'src/boot/x86/disk_reader.inc',
        'src/boot/x86/kernel_loader_disk.asm', 'scripts/run_qemu.py', 'tests/boot_smoke.py']),
    ('F03', '3372aad1969ebf41bc4734a17fa042dd125f2750', [
        'scripts/make_boot_disk.py', 'src/boot/x86/disk_loader.inc',
        'src/boot/x86/kernel_loader_bios.asm', 'src/boot/x86/kernel_loader_iso_file.asm',
        'src/user/services/boot_payload_source.hpp', 'src/user/services/file_ui.cpp',
        'tests/boot_disk_host.py', 'tests/boot_disk_guest.py',
        'tests/boot_payload_source_host.py', 'tests/fixtures/boot_payload_source.cpp',
        'tests/streamed_boot_guest.py']),
    ('F04', '46afbfa4336914ab599fe8aa4cf62e572676370a', [
        'src/user/loader/read_chunks.hpp', 'src/user/loader/image_reader.hpp',
        'src/user/loader/dynamic/bootstrap.cpp', 'src/user/loader/dynamic/bootstrap_image.hpp',
        'src/user/loader/dynamic/closure.cpp', 'scripts/dynamic_preflight.cpp',
        'scripts/build_dynamic_generation_probe.py', 'scripts/build_dynamic_launcher.py',
        'scripts/build_dynamic_program.py', 'scripts/build_dynamic_terminal_supervisor.py',
        'scripts/build_installed_dynamic_tls.py']),
    ('F05', frozen.BASE, [
        'src/kernel/core/object_table.hpp', 'src/kernel/core/thread_lifecycle.hpp',
        'src/shared/include/xos/process_abi.hpp', 'src/shared/include/xos/process_budget_abi.hpp']),
    ('F06', '45c710c22edf8eadca79b5ca5c53eb6389630ded', [
        'src/shared/include/xos/thread_abi.hpp', 'src/user/include/xos/thread_core.hpp',
        'src/ports/glibc/sysdeps/xos/xos/thread.h', 'src/ports/glibc/sysdeps/xos/xos/sleep.h',
        'src/ports/glibc/sysdeps/xos/xos_thread_name.c', 'src/ports/glibc/sysdeps/xos/xos_thread_tls.h',
        'scripts/build_task_capacity_probe.py', 'tests/extended_threads_guest.py']),
    ('F05/F06/F07', '657ba0d0d992ecf055865a67ad97b774ca82edb4', [
        'src/kernel/arch/x86_64/tasks.cpp', 'src/kernel/core/anonymous_reservations.hpp',
        'src/kernel/core/vm_areas.hpp', 'src/shared/include/xos/vm_abi.hpp',
        'src/user/include/xos/vm.hpp', 'src/ports/glibc/sysdeps/xos/xos/vm.h',
        'tests/kernel_copyout_host_test.cpp', 'tests/kernel_copyout_host_test.py']),
    ('F08/profile integration', '285bf97c7359e081c0389aa662a87f047b86cfb1', [
        'src/shared/include/xos/resource_capacity.h', 'src/shared/include/xos/resource_limits.h',
        'src/shared/include/xos/resource_profile.h',
        'src/ports/glibc/sysdeps/xos/xos/resource_capacity.h',
        'src/ports/glibc/sysdeps/xos/xos/resource_limits.h',
        'src/ports/glibc/sysdeps/xos/xos/resource_profile.h',
        'src/ports/glibc/sysdeps/xos/getrlimit.c', 'src/ports/glibc/sysdeps/xos/getdtsz.c',
        'src/ports/glibc/sysdeps/xos/xos_file_limits.h',
        'src/ports/glibc/patches/0043-xos-sysconf-open-max.patch',
        'scripts/resource_capacity_manifest.py', 'scripts/user_build.py',
        'scripts/build_threading_sdk.py', 'scripts/build_glibc_sdk.py',
        'scripts/build_glibc_shared_runtime.py', 'scripts/build_glibc_terminal_support.py',
        'scripts/work_disk.py', 'scripts/xypm_image.py', 'scripts/package_release.py',
        'scripts/release_smoke.py', 'tests/resource_profile_integration_host.py']),
    ('F09', '0b16ab7cfe4c8a50427bf408a18903f957c3921f', [
        'src/user/drivers/virtio_block.cpp', 'src/user/drivers/virtio_block.hpp',
        'src/user/services/block_backend.cpp', 'src/user/services/block_backend.hpp',
        'src/user/services/fatfs_diskio.cpp', 'tests/virtio_block_guest.py',
        'tests/fixtures/ipc_device/virtio_block_host.cpp',
        'tests/fixtures/ipc_device/block_backend_guest.cpp',
        'tests/fixtures/fatfs_diskio/diskio_cases.cpp']),
]


def main():
    final = frozen.Snapshot(frozen.FINAL)
    rows, checks = [], []
    try:
        for group, revision, paths in GROUPS:
            source = frozen.Snapshot(revision)
            try:
                for path in paths:
                    expected, actual = source.path(path).read_bytes(), final.path(path).read_bytes()
                    rows.append({'module': group, 'source': source.commit, 'path': path,
                                 'source_blob': source.entries[path]['oid'],
                                 'final_blob': final.entries[path]['oid'],
                                 'source_mode': source.entries[path]['mode'],
                                 'final_mode': final.entries[path]['mode'],
                                 'sha256': hashlib.sha256(actual).hexdigest(),
                                 'status': 'PASS' if expected == actual and source.entries[path]['mode'] == final.entries[path]['mode'] else 'DIFF'})
            finally:
                source.close()
        for filename in ('resource_capacity.h', 'resource_limits.h', 'resource_profile.h'):
            native = 'src/shared/include/xos/' + filename
            gnu = 'src/ports/glibc/sysdeps/xos/xos/' + filename
            checks.append({'check': 'native/GNU source header equality: ' + filename,
                           'status': 'PASS' if final.path(native).read_bytes() == final.path(gnu).read_bytes() else 'FAIL'})
        for filename in ('kernel_loader.asm', 'kernel_loader_iso.asm', 'kernel_loader_bios.asm'):
            text = final.path('src/boot/x86/' + filename).read_text()
            checks.append({'check': 'firmware normalizer call and include: ' + filename,
                           'status': 'PASS' if 'call normalize_memory_map' in text and '%include "memory_map.inc"' in text else 'FAIL'})
        publisher = final.path('scripts/make_boot_disk.py').read_text()
        checks.append({'check': 'one captured payload hash assignment in publisher',
                       'status': 'PASS' if len(re.findall(r'^\s*payload_hash\s*=', publisher, re.M)) == 1
                       and 'payload_hash = digest(payload) if payload else None' in publisher else 'FAIL'})
        builder_source = frozen.Snapshot('285bf97c7359e081c0389aa662a87f047b86cfb1')
        try:
            expected = builder_source.path('scripts/build.py').read_text()
            combined = final.path('scripts/build.py').read_text()
            restored = combined
            additions = [
                ('for name in ("boot_sector_iso", "kernel_loader_iso", "kernel_loader_iso_file",\n'
                 '                 "boot_sector_disk", "kernel_loader_disk"):',
                 'for name in ("boot_sector_iso", "kernel_loader_iso", "kernel_loader_iso_file"):'),
                ('                      "boot_sector_disk.bin", "kernel_loader_disk.bin",\n', ''),
                ('        "disk_boot_profile": "bios_edd_xosboot1",\n', ''),
            ]
            for present, original in additions:
                assert restored.count(present) == 1
                restored = restored.replace(present, original)
            checks.append({'check': 'combined build.py equals prepared mixed-profile builder plus exactly three BIOS disk additions',
                           'source': builder_source.commit, 'source_blob': builder_source.entries['scripts/build.py']['oid'],
                           'final_blob': final.entries['scripts/build.py']['oid'],
                           'sha256': hashlib.sha256(combined.encode()).hexdigest(),
                           'status': 'PASS' if restored == expected else 'FAIL'})
            (OUT / 'composite_build.diff').write_bytes(frozen.git('diff', builder_source.commit, final.commit, '--', 'scripts/build.py'))
        finally:
            builder_source.close()
        result = {'status': 'PASS' if all(row['status'] == 'PASS' for row in rows + checks) else 'REVIEW',
                  'final': final.commit, 'checked_files': len(rows), 'files': rows, 'structural_checks': checks,
                  'scope': 'Exact Git blob retention against selected reviewed snapshots, with basic shared-header/include checks. Composite build.py is separately reviewed, not claimed byte-identical to standalone module snapshots.'}
        frozen.save('source_retention.json', result)
        print(json.dumps({'status': result['status'], 'checked_files': len(rows),
                          'differences': [row for row in rows if row['status'] != 'PASS'],
                          'structural_checks': checks}, indent=2))
    finally:
        final.close()


if __name__ == '__main__':
    main()
