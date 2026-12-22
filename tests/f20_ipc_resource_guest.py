#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Sample the production IPC pools while ordinary guest processes fill them."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, check_result, sha, write_report
from task_smoke import send_bytes, pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


def snapshot(guest):
    reply = command(guest, 'ipc-info', b'[ipc-resources-detail]')
    pools = re.search(
        rb'\[ipc-resources\] at_ns=(\d+) endpoints=(\d+)/(\d+) notifications=(\d+)/(\d+) '
        rb'wait_sets=(\d+)/(\d+) grants=(\d+)/(\d+) mappings=(\d+)/(\d+) calls=(\d+)/(\d+)',
        reply,
    )
    details = re.search(
        rb'\[ipc-resources-detail\] queued=(\d+) delivered=(\d+) backing_pages=(\d+) mapped_pages=(\d+)',
        reply,
    )
    if not pools or not details:
        raise AssertionError(f'missing IPC observations: {reply!r}')
    return {'at_ns': int(pools[1]), 'pools': list(map(int, pools.groups()[1:])),
            'details': list(map(int, details.groups()))}


def run(guest, report):
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    pump(guest, 0.5)
    baseline = resources(guest)
    initial = snapshot(guest)
    if initial['pools'] != [0, 32, 0, 32, 0, 32, 0, 16, 0, 64, 0, 32] or any(initial['details']):
        raise AssertionError(f'unexpected stock IPC state: {initial}')
    report['empty'] = initial

    pids = []
    for mode in ('mixed', *('endpoints',) * 4):
        start = len(guest.output)
        launched = command(guest, f'spawn-file /bin/ipc_resources.elf {mode}', b'started pid=')
        match = re.search(rb'started pid=(\d+)', launched)
        if not match:
            raise AssertionError(f'IPC worker did not start: {launched!r}')
        guest.expect(b'F20_IPC_RESOURCES_HELD', start=start)
        pids.append(int(match[1]))
    result = command(guest, 'exec-file /bin/ipc_resources.elf endpoints', b'kind=', timeout=30)
    check_result(result, 0, (b'F20_IPC_RESOURCE_FULL',))

    full = snapshot(guest)
    if full['pools'] != [32, 32, 1, 32, 1, 32, 1, 16, 1, 64, 0, 32] or full['details'] != [0, 0, 1, 1]:
        raise AssertionError(f'full IPC state disagrees with four endpoint workers and one mixed-object worker: {full}')
    report['full'] = full
    for pid in pids:
        command(guest, f'kill {pid}', b'kill: accepted')
        command(guest, f'wait {pid}', b'kind=killed')
    reclaimed = snapshot(guest)
    if (reclaimed['pools'], reclaimed['details']) != (initial['pools'], initial['details']):
        raise AssertionError(f'IPC did not reclaim initial resources: {reclaimed}')
    if not initial['at_ns'] <= full['at_ns'] <= reclaimed['at_ns'] or resources(guest) != baseline:
        raise AssertionError('IPC sample times or global task/page reclamation differ')
    report['reclaimed'] = reclaimed
    report['resources_before_and_after'] = baseline


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    sdk = system / 'sdk'
    binding = bind_system(system)
    args.output.mkdir(parents=True, exist_ok=False)
    fixture = ROOT / 'tests/fixtures/ipc_v1/f20_resource_worker.cpp'
    binary = args.output / 'ipc_resources.elf'
    report = {'status': 'failed', 'build_id': binding['build_id'],
              'system_manifest_sha256': sha(system / 'manifest.json'),
              'iso_sha256': sha(system / 'xos-install.iso'),
              'sdk_manifest_sha256': sha(sdk / 'manifest.json'),
              'fixture_sha256': sha(fixture), 'runner_sha256': sha(Path(__file__))}
    try:
        subprocess.run([tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-I', str(sdk / 'include'),
                        str(fixture), '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack',
                        '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'),
                        str(sdk / 'lib/libxos.a'), '-o', str(binary)], check=True)
        report['probe_sha256'] = sha(binary)
        with tempfile.TemporaryDirectory(prefix='f20_ipc_') as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/ipc_resources.elf', binary)
            guest = Guest(system / 'xos-install.iso', 'f20_ipc', iso=True,
                          work_disk=disk, qmp_enabled=False, log_dir=args.output)
            try:
                report['qemu_version'] = subprocess.check_output(
                    [guest.command[0], '--version'], text=True).splitlines()[0]
                run(guest, report)
            finally:
                guest.close()
                (args.output / 'guest.serial.log').write_bytes(guest.output)
        if (bind_system(system) != binding or report['fixture_sha256'] != sha(fixture)
                or report['runner_sha256'] != sha(Path(__file__))):
            raise AssertionError('system or probe input changed during the guest')
        report['status'] = 'passed'
    finally:
        write_report(args.output / 'report.json', report)
    print('PASS F20 IPC occupancy, denial, system endpoint saturation and reclamation')


if __name__ == '__main__':
    main()
