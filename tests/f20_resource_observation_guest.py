#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the F20 read-only resource observer against a matching XOS system."""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command
from shell_launch_support import bind_system, run_case, sha, write_report
from task_smoke import send_bytes, pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    binding = bind_system(system)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    sdk = system / 'sdk'
    fixture = ROOT / 'tests/fixtures/f20_resource_observation_guest.cpp'
    header = ROOT / 'src/user/include/xos/resource_observation.hpp'
    if sha(header) != sha(sdk / 'include/xos/resource_observation.hpp'):
        raise ValueError('installed observer header does not match this source')
    paths = (fixture, header, Path(__file__).resolve())
    inputs = {str(path.relative_to(ROOT)): sha(path) for path in paths}
    binary = output / 'f20_observation.elf'
    report = {'status': 'failed', 'system_build_id': binding['build_id'],
              'system_manifest_sha256': sha(system / 'manifest.json'),
              'sdk_manifest_sha256': sha(sdk / 'manifest.json'),
              'iso_sha256': sha(system / 'xos-install.iso'),
              'inputs': inputs, 'checks': []}
    try:
        compile_probe = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS,
                         '-I', str(sdk / 'include'),
                         str(fixture), '-nostdlib', '-static', '-no-pie',
                         '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack',
                         '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'),
                         str(sdk / 'lib/libxos.a'), '-o', str(binary)]
        with (output / 'compile.log').open('w') as stream:
            subprocess.run(compile_probe, stdout=stream, stderr=subprocess.STDOUT, check=True)
        report['probe_sha256'] = sha(binary)

        with tempfile.TemporaryDirectory(prefix='f20_observation_') as temp:
            disk = Path(temp) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/f20_observation.elf', binary)
            guest = Guest(system / 'xos-install.iso', 'f20_observation', iso=True,
                          work_disk=disk, qmp_enabled=False, log_dir=output)
            try:
                report['qemu_version'] = subprocess.check_output(
                    [guest.command[0], '--version'], text=True).splitlines()[0]
                guest.expect(b'xos64> ', timeout=60)
                send_bytes(guest, b'run\r')
                guest.expect_supervisor(trace=True, timeout=60)
                command(guest, 'demo quiet', b'demo tasks')
                pump(guest, 0.5)
                for run in range(1, 3):
                    run_case(guest, report, f'resource_observation_{run}', 'xsh',
                             'exec-file /bin/f20_observation.elf',
                             (b'F20_OBSERVATION_OK native_resources vma_change deadline recovery',))
            finally:
                guest.close()
                (output / 'guest.serial.log').write_bytes(guest.output)
        if bind_system(system) != binding or inputs != {
                str(path.relative_to(ROOT)): sha(path) for path in paths}:
            raise ValueError('inputs changed during the guest run')
        report['status'] = 'passed'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        write_report(output / 'report.json', report)
    print('PASS F20 native resource observation guest (two executions)')


if __name__ == '__main__':
    main()
