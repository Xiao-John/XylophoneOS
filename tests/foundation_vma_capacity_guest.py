#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Actual sys67 capacity, copyout, fragment rollback and reclamation gate."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from foundation_memory_guest import command_recipe
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, check_result, sha, write_report
from task_smoke import send_bytes, pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


def compiler_recipe(arguments, system, output):
    roots = ((output, '${OUTPUT}'), (system, '${SYSTEM}'), (ROOT, '${SOURCE}'))
    roots = sorted(roots, key=lambda entry: len(entry[0].parts), reverse=True)
    recipe = ['${TARGET_CXX}']
    for argument in arguments[1:]:
        path = Path(argument)
        for root, placeholder in roots:
            if path.is_relative_to(root):
                argument = f'{placeholder}/{path.relative_to(root).as_posix()}'
                break
        recipe.append(argument)
    return recipe


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    output = args.output.resolve()
    binding = bind_system(system)
    policy = binding['resource_capacity']['virtual_memory']
    if json.loads((system / 'sdk/manifest.json').read_text())['resource_capacity']['virtual_memory'] != policy:
        raise ValueError('installed SDK and kernel capacity manifests disagree')
    if (system / 'sdk/include/xos/resource_profile.h').read_bytes() != (system / 'resource_include/xos/resource_profile.h').read_bytes():
        raise ValueError('installed SDK and kernel policy headers disagree')
    output.mkdir(parents=True, exist_ok=False)
    paths = ['tests/fixtures/foundation_memory/vma_capacity_guest.cpp', 'tests/foundation_vma_capacity_guest.py',
             'src/shared/include/xos/vm_abi.hpp', 'src/user/include/xos/vm.hpp', 'scripts/work_disk.py']
    report = {'status': 'failed', 'scope': 'actual VMA query/copyout/fragment limits and recovery',
              'system_build_id': binding['build_id'], 'system_manifest_sha256': sha(system / 'manifest.json'),
              'image_sha256': sha(system / 'xos-install.iso'), 'policy': policy,
              'inputs': {name: sha(ROOT / name) for name in paths}, 'checks': [], 'commands': []}
    guest = None
    try:
        sdk = system / 'sdk'
        binary = output / 'vma_capacity.elf'
        build = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-I', str(sdk / 'include'), str(ROOT / paths[0]),
                 '-nostdlib', '-static', '-no-pie', '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack',
                 '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), str(sdk / 'lib/libxos.a'), '-o', str(binary)]
        report['commands'].append(compiler_recipe(build, system, output))
        with (output / 'compile.log').open('w') as log:
            subprocess.run(build, stdout=log, stderr=subprocess.STDOUT, check=True)
        report['probe_sha256'] = sha(binary)
        with tempfile.TemporaryDirectory(prefix='f07_vma_') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/vma_capacity.elf', binary)
            guest = Guest(system / 'xos-install.iso', 'f07_vma', work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            report['qemu_command'] = command_recipe(guest.command, system, disk, guest)
            guest.expect(b'xos64> ', timeout=60)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=60)
            pump(guest, 1)
            baseline = resources(guest)
            result = command(guest, 'exec-file /bin/vma_capacity.elf', b'kind=', timeout=240)
            expected = (f"F07_VM_CAPACITY_OK anon={policy['anonymous_fragments']} other={policy['other_fragments']} "
                        'query=strict copyout=atomic fragments=exact hidden=preserved reclaim=ok').encode()
            check_result(result, 0, (expected,))
            observed = re.search(rb'F07_VM_CAPACITY_OK anon=(\d+) other=(\d+)', result)
            if not observed or tuple(map(int, observed.groups())) != (policy['anonymous_fragments'], policy['other_fragments']):
                raise ValueError('running capacity differs from bound system/SDK policy')
            if resources(guest) != baseline:
                raise ValueError('VMA capacity probe left resources allocated')
            report['resource_baseline'] = baseline
            report['checks'] = ['actual_policy_matches_build_and_compiled_sdk', 'legacy_info_and_strict_new_request',
                                'readonly_tail_atomic_copyout_alias_and_bounds', 'hidden_decommit_recommit_wx',
                                'fragment_exhaustion_rollback_merge_split_reclaim']
        if bind_system(system) != binding:
            raise ValueError('system inputs changed')
        for name, digest in report['inputs'].items():
            if sha(ROOT / name) != digest:
                raise ValueError('guest input changed: ' + name)
        report['status'] = 'passed'
    finally:
        if guest:
            (output / 'guest.serial.log').write_bytes(guest.output)
            guest.close()
        write_report(output / 'report.json', report)
    print('PASS F07 actual VMA capacity guest')


if __name__ == '__main__':
    main()
