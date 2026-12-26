#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Real Files pins, large ELF closure admission, mapping and protection faults.

The fixture interpreter is a linked PIC function, not GNU rtld. This gate does
not claim a complete glibc dynamic-runtime qualification.
"""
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
from dynamic_artifacts import INTERPRETER
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, check_result, sha, write_report
from task_smoke import send_bytes, pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'fixture-build', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    system, fixture = args.system.resolve(strict=True), args.fixture_build.resolve(strict=True)
    output = args.output.resolve()
    binding = bind_system(system)
    original = json.loads((fixture / 'report.json').read_text())
    if original['status'] != 'passed' or original.get('producer', {}).get('large_closure') != 'passed':
        raise ValueError('run dynamic_closure_host.py for this source before the guest gate')
    for name, digest in original['sources'].items():
        if sha(ROOT / name) != digest:
            raise ValueError('fixture source changed: ' + name)
    for name, digest in original['fixtures'].items():
        if sha(fixture / name) != digest:
            raise ValueError('linked fixture changed: ' + name)
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'scope': 'large native closure reader and mapping; no GNU rtld claim',
              'system_build_id': binding['build_id'], 'system_manifest_sha256': sha(system / 'manifest.json'),
              'image_sha256': sha(system / 'xos-install.iso'), 'fixture_report_sha256': sha(fixture / 'report.json'),
              'checks': [], 'commands': [], 'inputs': {}}
    paths = ('tests/fixtures/dynamic_reader_guest.cpp', 'tests/foundation_dynamic_reader_guest.py',
             'src/user/loader/glibc_d1/image_mapping.hpp')
    report['inputs'] = {name: sha(ROOT / name) for name in paths}
    guest = None
    try:
        root_hash = sha(fixture / 'generation.bin')
        root_array = '{' + ','.join(str(value) for value in bytes.fromhex(root_hash)) + '}'
        (output / 'dynamic_reader_roots.hpp').write_text(
            'inline constexpr xos::dynamic::launch_policy dynamic_reader_approved'
            '{1,0,1,0,0,{0xb1},{{{101,' + root_array + '},"/generations/one.bin"}}};\n')
        sdk = system / 'sdk'
        binary = output / 'dynamic_reader.elf'
        build = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-I', str(sdk / 'include'),
                 '-I', str(ROOT / 'src/user/loader'), '-I', str(output),
                 str(ROOT / paths[0]), '-nostdlib', '-static', '-no-pie',
                 '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                 '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), '-Wl,--start-group',
                 str(sdk / 'lib/libxos_loader.a'), str(sdk / 'lib/libxos.a'), '-Wl,--end-group',
                 '-o', str(binary)]
        report['commands'].append(build)
        with (output / 'compile.log').open('w') as log:
            subprocess.run(build, stdout=log, stderr=subprocess.STDOUT, check=True)
        report['probe_sha256'] = sha(binary)
        with tempfile.TemporaryDirectory(prefix='f04_dynamic_') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            for path in ('/app', '/usr', '/usr/lib', '/usr/lib/xos', '/usr/lib/xos/glibc_dynamic_v1',
                         '/lib', '/generations', '/bin'):
                transfer(disk, 'mkdir', path)
            for name, path in (('bootstrap.elf', '/app/bootstrap'), ('interpreter.so', INTERPRETER),
                               ('main.elf', '/app/main'), ('library.so', '/lib/libstdc++.so.6'),
                               ('generation.bin', '/generations/one.bin')):
                transfer(disk, 'import', path, fixture / name)
            transfer(disk, 'import', '/bin/dynamic_reader.elf', binary)
            guest = Guest(system / 'xos-install.iso', 'f04_dynamic', work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            report['qemu_command'] = guest.command
            guest.expect(b'xos64> ', timeout=60)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=60)
            pump(guest, 1)
            baseline = resources(guest)
            result = command(guest, 'exec-file /bin/dynamic_reader.elf', b'kind=', timeout=180)
            check_result(result, 0, (b'F04_DYNAMIC_LARGE_OK roles=4 pins=verified mapped=3 bytes=exact bss=zero rx=executed reuse=ok',))
            if resources(guest) != baseline:
                raise ValueError('successful closure left resources allocated')
            report['checks'].append('four_large_pins_three_exact_mappings_bss_rx_release_reuse')
            for mode in ('readonly', 'nx'):
                result = command(guest, 'exec-file /bin/dynamic_reader.elf ' + mode, b'kind=', timeout=180)
                intended = re.search(rb'F04_EXPECT_FAULT ' + mode.encode() + rb' address=(\d+)', result)
                fault = re.search(rb'event=fault pid=(\d+) vector=14 rip=(0x[0-9a-f]+) cr2=(0x[0-9a-f]+)', result)
                waited = re.search(rb'\[wait\] pid=(\d+) kind=faulted code=0\b', result)
                if not (intended and fault and waited and fault[1] == waited[1]
                        and int(intended[1]) == int(fault[3], 16)
                        and (int(fault[2], 16) == int(fault[3], 16)) == (mode == 'nx')):
                    raise ValueError('missing exact protection fault: ' + mode)
                if resources(guest) != baseline:
                    raise ValueError('faulted closure left resources allocated: ' + mode)
                report['checks'].append('large_closure_' + mode + '_fault_and_reclaim')
            report['resource_baseline'] = baseline
        if bind_system(system) != binding:
            raise ValueError('system inputs changed')
        for name, digest in report['inputs'].items():
            if sha(ROOT / name) != digest:
                raise ValueError('guest source changed: ' + name)
        if sha(fixture / 'generation.bin') != root_hash:
            raise ValueError('approved generation changed')
        report['status'] = 'passed'
    finally:
        if guest:
            (output / 'guest.serial.log').write_bytes(guest.output)
            guest.close()
        write_report(output / 'report.json', report)
    print('PASS F04 large native closure reader guest')


if __name__ == '__main__':
    main()
