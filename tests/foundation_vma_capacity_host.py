#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Configured production VMA intervals, copyout, policy binding and lifecycle."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from resource_capacity_manifest import capacity_values, resource_capacity_manifest_entry, write_resource_profile
from shell_launch_support import sha, write_report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    sources = ['src/kernel/core/vm_areas.hpp', 'src/kernel/core/anonymous_reservations.hpp',
               'src/kernel/core/user_copyout.hpp', 'src/kernel/core/memory.cpp',
               'src/kernel/runtime/tasks.cpp', 'src/kernel/arch/x86_64/paging.cpp',
               'src/shared/include/xos/vm_abi.hpp', 'src/user/include/xos/vm.hpp',
               'src/ports/glibc/sysdeps/xos/xos/vm.h', 'src/ports/glibc/sysdeps/xos/Makefile',
               'scripts/resource_capacity_manifest.py', 'scripts/build.py', 'scripts/user_build.py',
               'scripts/work_disk.py',
               'scripts/xypm_image.py', 'scripts/package_release.py', 'scripts/release_smoke.py',
               'tests/work_disk_cache.py', 'tests/xypm_host_cache.py',
               'scripts/work_disk_host.cpp', 'scripts/xypm_disk_host.cpp', 'src/user/services/fatfs_unicode.cpp',
               'src/third_party/fatfs/ff.c',
               'scripts/build_glibc_sdk.py', 'scripts/build_threading_sdk.py',
               'tests/fixtures/foundation_memory/vma_capacity.cpp', 'tests/foundation_vma_capacity_host.py',
               'tests/kernel_copyout_host_test.py', 'tests/kernel_copyout_host_test.cpp',
               'tests/foundation_vma_host.py', 'tests/fixtures/foundation_memory/vma_lifecycle.cpp',
               'tests/fixtures/foundation_memory/continuation_grant_teardown.cpp',
               'tests/fixtures/vm1/reservations_test.cpp']
    for folder in ('src/shared/include/xos', 'src/ports/glibc/sysdeps/xos/xos'):
        sources += [folder + '/resource_capacity.h', folder + '/resource_profile.h']
    sources += [str(path.relative_to(ROOT)) for path in sorted((ROOT / 'src/third_party/fatfs').glob('*.h'))]
    report = {'status': 'failed', 'guest': 'not_run', 'results': [], 'commands': [],
              'sources': {name: sha(ROOT / name) for name in sources}}

    def run(name, command, expected=0):
        report['commands'].append({'name': name, 'argv': [str(value).replace(str(ROOT), '.') for value in command]})
        env = os.environ.copy()
        env['ASAN_OPTIONS'] = 'detect_leaks=0:abort_on_error=1'
        result = subprocess.run(command, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (output / (name + '.log')).write_bytes(result.stdout)
        if (expected == 0 and result.returncode) or (expected != 0 and not result.returncode):
            raise RuntimeError(name + ' returned ' + str(result.returncode))
        report['results'].append({'name': name, 'status': 'passed', 'returncode': result.returncode})

    try:
        compiler = os.environ.get('CXX', 'c++')
        compiler_path = Path(shutil.which(compiler)).resolve(strict=True)
        report['compiler'] = {'name': compiler_path.name, 'sha256': sha(compiler_path),
                              'version': subprocess.check_output([compiler, '--version'], text=True).splitlines()[0]}
        # This fixture also compiles the x86-64 GNU SDK's inline int 0x80 wrapper.
        pc_target = ['-arch', 'x86_64'] if sys.platform == 'darwin' else []
        common = [compiler, *pc_target, '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Wconversion', '-Wshadow', '-Werror',
                  '-iquote', str(ROOT), '-I', str(ROOT / 'src/kernel/include')]
        fixture = ROOT / 'tests/fixtures/foundation_memory/vma_capacity.cpp'
        for name, anonymous, other in (('small', 32, 32), ('default', 256, 512),
                                        ('extended', 512, 1024), ('maximum', 4096, 4096)):
            options = {'vma_anonymous_capacity': anonymous, 'vma_other_capacity': other}
            profile = output / (name + '_include')
            header = write_resource_profile(profile, **options)
            policy = resource_capacity_manifest_entry(**options)['virtual_memory']
            assert policy['anonymous_fragments'] == anonymous and policy['other_fragments'] == other
            (output / (name + '_policy.json')).write_text(json.dumps(policy, indent=2) + '\n')
            for sanitized in (False, True):
                label = name + ('_sanitized' if sanitized else '')
                binary = output / label
                flags = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer'] if sanitized else []
                run(label + '_compile', [*common, '-I', str(header.parent.parent), '-I', str(ROOT / 'src/shared/include'),
                                         *flags, str(fixture), '-o', str(binary)])
                run(label, [str(binary)])
        for key in ('vma_anonymous_capacity', 'vma_other_capacity'):
            for value in (0, 31, 4097, True, 64.0, '64'):
                try:
                    capacity_values(**{key: value})
                except ValueError:
                    pass
                else:
                    raise AssertionError('accepted invalid build profile: ' + key)
        report['results'].append({'name': 'profile_validation_and_matching_manifest', 'status': 'passed'})
        assert (ROOT / 'src/shared/include/xos/resource_capacity.h').read_bytes() == (
            ROOT / 'src/ports/glibc/sysdeps/xos/xos/resource_capacity.h').read_bytes()
        assert (ROOT / 'src/shared/include/xos/resource_profile.h').read_bytes() == (
            ROOT / 'src/ports/glibc/sysdeps/xos/xos/resource_profile.h').read_bytes()
        # The installed policy must reject a client/compiler trying to override it.
        header_probe = output / 'profile_probe.cpp'
        header_probe.write_text('#include <xos/resource_capacity.h>\nint main() {}\n')
        run('conflicting_profile_rejected', [compiler, '-std=c++20', '-fsyntax-only',
            '-DXOS_VMA_ANONYMOUS_CAPACITY=256', '-I', str(output / 'extended_include'),
            '-I', str(ROOT / 'src/shared/include'), str(header_probe)], expected=1)
        c_probe = output / 'vm_abi.c'
        c_probe.write_text('#include <xos/vm.h>\nint64_t query(struct xos_vm_capacity_info* p) { return xos_vm_capacity(p); }\n')
        run('glibc_c_query_header', [os.environ.get('CC', 'cc'), *pc_target, '-std=c11', '-Wall', '-Wextra', '-Werror',
                                    '-fsyntax-only', '-I', str(ROOT / 'src/ports/glibc/sysdeps/xos'), str(c_probe)])
        run('fat_host_tool_profile_dependency', [sys.executable, '-c',
            'import sys;sys.path.insert(0,"scripts");from work_disk import host_tool;print(host_tool())'])
        run('work_disk_profile_snapshot_cache', [sys.executable, str(ROOT / 'tests/work_disk_cache.py')])
        run('xypm_profile_snapshot_cache', [sys.executable, str(ROOT / 'tests/xypm_host_cache.py')])
        run('copyout_real_cow', [sys.executable, str(ROOT / 'tests/kernel_copyout_host_test.py')])
        run('lifecycle_sanitized', [sys.executable, str(ROOT / 'tests/foundation_vma_host.py'),
                                  '--out', str(output / 'lifecycle'), '--sanitize'])
        for name, digest in report['sources'].items():
            if sha(ROOT / name) != digest:
                raise ValueError('source changed during host gate: ' + name)
        report['status'] = 'passed'
    finally:
        write_report(output / 'report.json', report)
    print('PASS F07 capacity host: four profiles, 192000 model operations, actual COW copyout and lifecycle')


if __name__ == '__main__':
    main()
