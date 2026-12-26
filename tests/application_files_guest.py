# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""One native application-volume write/replace/sync and cold-restart flow."""
import argparse
import hashlib
import json
from pathlib import Path
import re

from boot_smoke import Guest
from foundation_memory_guest import verify_system
from task_smoke import send_bytes


def command(guest, line, marker=b'[app-files] result=0'):
    start = len(guest.output)
    send_bytes(guest, line.encode() + b'\r')
    guest.expect(marker, start=start, timeout=25)
    guest.expect(b'xsh> ', start=start, timeout=25)
    return bytes(guest.output[start:])


def metadata(output):
    match = re.search(rb'\[app-file\] id=(\d+) size=(\d+) generation=(\d+)', output)
    if not match:
        raise AssertionError('missing application metadata')
    return tuple(map(int, match.groups()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--work-disk', type=Path, required=True,
                        help='new explicitly prepared application work disk; this test writes named files')
    args = parser.parse_args()
    system = args.system.resolve()
    disk = args.work_disk.resolve()
    identity = verify_system(system)
    report = {'status': 'failed', **identity, 'checks': [], 'work_disk_bytes': disk.stat().st_size,
              'scope': 'native Files/SDK application volume; one cold restart after real sync'}
    far = (1 << 32) + 4094
    payload = b'persistent-v1'
    preserved = None
    try:
        for iteration in range(2):
            guest = Guest(system / 'xos-install.iso', f'application_files_{iteration}',
                          work_disk=disk, qmp_enabled=False, log_dir=system)
            try:
                guest.expect(b'xos64> ', timeout=30)
                send_bytes(guest, b'run\r')
                guest.expect_supervisor(timeout=30)
                command(guest, 'app-files state')
                if iteration == 0:
                    original = metadata(command(guest, 'app-files create app-old 0640'))
                    command(guest, f'app-files write app-old {far} persistent-v1')
                    command(guest, 'app-files create app-target 0640')
                    command(guest, 'app-files write app-target 0 old-target')
                    command(guest, 'app-files rename app-old app-target replace')
                    preserved = metadata(command(guest, 'app-files stat app-target'))
                    assert preserved[0] == original[0] and preserved[1] == far + len(payload)
                    command(guest, 'app-files sync')
                    report['checks'] += ['native_64bit_write', 'atomic_replace_preserves_source_identity', 'real_flush']
                    report['persistent_metadata'] = preserved
                else:
                    assert metadata(command(guest, 'app-files stat app-target')) == preserved
                    result = command(guest, f'app-files read app-target {far - 2} {len(payload) + 2}')
                    assert b'hex=0000' + payload.hex().encode() in result
                    report['checks'] += ['cold_identity_size_generation', 'cold_bytes_and_zero_hole']
                command(guest, 'app-files list')
            finally:
                guest.close()
                log = system / f'application_files_{iteration}_serial.log'
                report[f'boot_{iteration}_serial_sha256'] = hashlib.sha256(log.read_bytes()).hexdigest()
        report['status'] = 'passed'
        print('F26_APPLICATION_GUEST_PASS native_wire sparse64 atomic_replace sync cold_recovery')
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (system / 'application_files_guest_report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
