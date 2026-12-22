#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify authenticated Files resource readout under guest saturation and recovery."""

import argparse
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command
from shell_launch_support import bind_system, check_result, sha, write_report
from task_smoke import pump, send_bytes
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


COUNTS = rb'(\d+(?:,\d+)*)'
EOL = rb'\r?\n'


def numbers(field):
    return tuple(map(int, field.split(b',')))


def samples(output):
    data = bytes(output)
    pools = re.finditer(rb'F20_FILES_POOLS v=1 t=(\d+) used=' + COUNTS +
                        rb' peak=' + COUNTS + rb' limit=' + COUNTS +
                        rb' cleanup=(\d+) staging=(\d+)' + EOL, data)
    storage = {int(t): val.decode() for t, val in re.findall(
        rb'F20_FILES_STORAGE v=1 t=(\d+) identities=[\d,]+ bytes=([\d,]+|\d+,unknown|unavailable)' + EOL, data)}
    rejections = {int(t): (numbers(count), int(space)) for t, count, space in re.findall(
        rb'F20_FILES_REJECT v=1 t=(\d+) count=' + COUNTS + rb' no_space=(\d+)' + EOL, data)}
    result = []
    for match in pools:
        stamp, used, peak, limit, cleanup, staging = match.groups()
        stamp = int(stamp)
        if stamp in storage and stamp in rejections:
            count, space = rejections[stamp]
            result.append({'observed_ns': stamp, 'used': numbers(used), 'peak': numbers(peak),
                           'limits': numbers(limit), 'cleanup_pending': int(cleanup), 'staging': int(staging),
                           'volume_bytes': storage[stamp], 'rejections': count, 'no_space': space})
    return result


def wait_for_sample(guest, start=0):
    for _ in range(30):
        seen = samples(guest.output[start:])
        if seen:
            return seen[-1]
        pump(guest, 0.15)
    raise AssertionError('no complete Files sample observed')


def operator_sample(guest):
    response = command(guest, 'files-resources', b'[files-resources-detail]')
    pools = re.search(
        rb'\[files-resources\] at_ns=(\d+) sessions=(\d+)/(\d+) handles=(\d+)/(\d+)'
        rb' descriptions=(\d+)/(\d+) objects=(\d+)/(\d+)' + EOL, response)
    detail = re.search(
        rb'\[files-resources-detail\] closing=(\d+) pinned=(\d+) mounted=(\d+)'
        rb' recovery_failed=(\d+) bytes=(\d+/\d+|unknown)' + EOL, response)
    if not pools or not detail:
        raise AssertionError(f'incomplete authenticated Files sample: {response!r}')
    values = tuple(map(int, pools.groups()))
    return {'observed_ns': values[0], 'used': values[1::2], 'limits': values[2::2],
            'closing': int(detail[1]), 'pinned': int(detail[2]), 'mounted': int(detail[3]),
            'recovery_failed': int(detail[4]), 'volume_bytes': detail[5].decode()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    out = args.output.resolve()
    manifest = bind_system(system)
    console_probe = bool(manifest.get('files_uncertain_probe'))
    sdk = system / 'sdk'
    policy = manifest['resource_capacity']
    fixture = ROOT / 'tests/fixtures/file_semantics/files_resource_observation_guest.cpp'
    source_paths = (Path(__file__).resolve(), fixture,
                    ROOT / 'src/user/services/files.cpp',
                    ROOT / 'src/user/services/files_resource_observation.hpp',
                    ROOT / 'src/user/sdk/file_client.cpp',
                    ROOT / 'src/shared/include/xos/file_abi.hpp',
                    ROOT / 'src/user/programs/supervisor.cpp')
    inputs = {str(path.relative_to(ROOT)): sha(path) for path in source_paths}
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'system_build_id': manifest['build_id'], 'inputs': inputs,
              'diagnostic_console_enabled': console_probe,
              'system_manifest_sha256': sha(system / 'manifest.json'),
              'sdk_manifest_sha256': sha(sdk / 'manifest.json'),
              'iso_sha256': sha(system / 'xos-install.iso')}
    binary = out / 'files_observation.elf'
    try:
        build = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-I', str(sdk / 'include'), str(fixture),
                 '-nostdlib', '-static', '-no-pie', '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack',
                 '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), str(sdk / 'lib/libxos.a'), '-o', str(binary)]
        with (out / 'compile.log').open('w') as log:
            subprocess.run(build, stdout=log, stderr=subprocess.STDOUT, check=True)
        report['elf_sha256'] = sha(binary)
        with TemporaryDirectory(prefix='f20_files_disk_') as directory:
            disk = Path(directory) / 'disk.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/files_observation.elf', binary)
            guest = Guest(system / 'xos-install.iso', 'f20_files', work_disk=disk, log_dir=out, qmp_enabled=False)
            try:
                report['qemu_version'] = subprocess.check_output(
                    [guest.command[0], '--version'], text=True).splitlines()[0]
                guest.expect(b'xos64> ', timeout=60)
                send_bytes(guest, b'run\r')
                guest.expect_supervisor(trace=True, timeout=60)
                command(guest, 'demo quiet', b'demo tasks')
                # Start after Files has finished reclaiming quieted demo sessions.
                pump(guest, 0.5)
                before = operator_sample(guest)
                baseline = wait_for_sample(guest, len(guest.output)) if console_probe else None
                start = len(guest.output)
                launched = command(guest, 'spawn-file /bin/files_observation.elf', b'started pid=')
                match = re.search(rb'started pid=(\d+)', launched)
                if not match:
                    raise AssertionError(f'Files worker did not launch: {launched!r}')
                guest.expect(b'F20_FILES_GUEST_HELD', start=start)
                busy = operator_sample(guest)
                pressure = wait_for_sample(guest, len(guest.output)) if console_probe else None
                command(guest, 'mkdir /f20_release', b'[files] directory created')
                completed = command(guest, 'wait ' + match[1].decode(), b'kind=', timeout=40)
                # The worker can complete during the mkdir acknowledgement.
                check_result(bytes(guest.output[start:]) + completed, 0,
                             (b'F20_FILES_GUEST_OK handles_released rejection_preserved',))
                pump(guest, 0.5)
                after = operator_sample(guest)
                handle_limit = policy['file_handles_per_session']
                limits = (policy['file_sessions'], policy['file_sessions'] * handle_limit,
                          policy['file_descriptions_system'], policy['file_objects_system'])
                if (any(item['limits'] != limits or not item['mounted'] or item['recovery_failed']
                        for item in (before, busy, after))
                        or busy['used'][0] != before['used'][0] + 1
                        or busy['used'][1] != before['used'][1] + handle_limit
                        or busy['used'][2] != before['used'][2] + handle_limit
                        or busy['used'][3] != before['used'][3]
                        or after['used'] != before['used'] or after['closing']
                        or not before['observed_ns'] <= busy['observed_ns'] <= after['observed_ns']):
                    raise AssertionError(f'expected authenticated Files saturation and reclamation: {before=}, {busy=}, {after=}')
                report.update(before=before, saturated=busy, reclaimed=after)
                if console_probe:
                    diagnostic_after = wait_for_sample(guest, len(guest.output))
                    if (pressure['used'][2] != handle_limit
                            or diagnostic_after['used'] != baseline['used']
                            or diagnostic_after['cleanup_pending'] or diagnostic_after['staging']
                            or diagnostic_after['peak'][2] != handle_limit
                            or diagnostic_after['rejections'][0] != baseline['rejections'][0] + 1
                            or diagnostic_after['no_space'] != baseline['no_space'] + 1
                            or not re.fullmatch(r'[1-9]\d*,\d+', diagnostic_after['volume_bytes'])):
                        raise AssertionError(
                            f'expected matching Files producer diagnostics: {baseline=}, {pressure=}, {diagnostic_after=}')
                    report['diagnostics'] = {'before': baseline, 'saturated': pressure,
                                             'reclaimed': diagnostic_after}
            finally:
                guest.close()
                (out / 'guest.serial.log').write_bytes(guest.output)
        if bind_system(system) != manifest or inputs != {
                str(path.relative_to(ROOT)): sha(path) for path in source_paths}:
            raise ValueError('inputs changed during run')
        report['status'] = 'passed'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        write_report(out / 'report.json', report)
    print('PASS F20 Files service resource observation guest')


if __name__ == '__main__':
    main()
