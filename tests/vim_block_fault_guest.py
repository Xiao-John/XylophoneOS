#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Inject a real QEMU block write error while Vim saves an edited file."""
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import re
import tempfile
import time
from unittest.mock import patch

import boot_smoke
from native_tls_guest import Guest, boot, command, create_fat32, transfer
from task_smoke import send_bytes


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'vim', 'terminfo', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--event', choices=('write_aio', 'flush_to_disk'), default='write_aio')
    parser.add_argument('--no-backup', action='store_true', help='inject during direct save without backup')
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = args.system / 'xos-install.iso'
    terminal = args.system / 'user_terminal.image.elf'
    report = {
        'status': 'failed',
        'scope': 'QEMU blkdebug EIO during interactive save',
        'event': args.event,
        'backup_enabled': not args.no_backup,
        'image_sha256': sha(image),
        'terminal_sha256': sha(terminal),
        'vim_sha256': sha(args.vim),
        'terminfo_sha256': sha(args.terminfo),
        'checks': [],
    }
    try:
        original = output / 'initial.txt'
        original.write_bytes(b'original\n')
        with tempfile.TemporaryDirectory(prefix='xos-vim-eio-') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            for directory in ('/bin', '/usr', '/usr/local', '/usr/local/share',
                              '/usr/local/share/terminfo', '/usr/local/share/terminfo/x'):
                transfer(disk, 'mkdir', directory)
            for destination, source in (
                ('/vim', args.vim), ('/sample', original),
                ('/bin/terminal.elf', terminal),
                ('/usr/local/share/terminfo/x/xterm', args.terminfo),
            ):
                transfer(disk, 'import', destination, source)

            base_command = boot_smoke.qemu_command

            def faultable_qemu(*positional, **keywords):
                result = base_command(*positional, **keywords)
                for index, value in enumerate(result):
                    if value.startswith('file=' + str(disk) + ','):
                        result[index] = value + ',id=workdisk,node-name=workraw,werror=report,rerror=report'
                        return result
                raise ValueError('work disk is absent from the QEMU command')

            with patch.object(boot_smoke, 'qemu_command', faultable_qemu):
                guest = Guest(image, 'vim_block_fault', iso=True, work_disk=disk, log_dir=output)
            with closing(guest):
                boot(guest)
                start = len(guest.output)
                send_bytes(guest, b'tty-run /vim -Nu NONE -i NONE -n /sample\r')
                try:
                    guest.expect(b'\x1b[23;1H', start=start, timeout=45)
                    send_bytes(guest, b'gg0iHELLO')
                    send_bytes(guest, b'\x1b')
                    time.sleep(1)
                    confirmation_start = len(guest.output)
                    send_bytes(guest, b':echo getline(1)\r')
                    guest.expect(b'HELLOoriginal', start=confirmation_start, timeout=45)
                    if args.no_backup:
                        option_start = len(guest.output)
                        send_bytes(guest, b':set nobackup nowritebackup\r')
                        guest.expect(b'nobackup nowritebackup', start=option_start, timeout=30)
                        time.sleep(0.5)
                    guest.qmp('stop')
                    nodes = guest.qmp('query-named-block-nodes')
                    file_node = next(node['node-name'] for node in nodes
                                     if node['drv'] == 'file' and node.get('file') == str(disk))
                    guest.qmp('blockdev-add', {
                        'driver': 'blkdebug', 'node-name': 'vimfault', 'image': file_node,
                        'inject-error': [{'event': args.event, 'errno': 5, 'once': True}],
                    })
                    guest.qmp('blockdev-reopen', {
                        'options': [{'driver': 'raw', 'node-name': 'workraw', 'file': 'vimfault'}],
                    })
                    guest.qmp('cont')
                    failure_start = len(guest.output)
                    send_bytes(guest, b':w\r')
                    if args.no_backup:
                        expected_error = b'E512:' if args.event == 'write_aio' else b'E514:'
                        guest.expect(expected_error, start=failure_start, timeout=45)
                        guest.expect(b'Original file may be lost or damaged', start=failure_start, timeout=45)
                    else:
                        guest.expect(b'E510:', start=failure_start, timeout=45)
                    guest.expect(b'Press ENTER', start=failure_start, timeout=45)
                    report['checks'].append('injected_eio_save_rejected')
                    send_bytes(guest, b'\r')
                    time.sleep(0.5)
                    dirty_start = len(guest.output)
                    send_bytes(guest, b':q\r')
                    guest.expect(b'E37:', start=dirty_start, timeout=45)
                    report['checks'].append('failed_save_retains_modified_buffer')
                    send_bytes(guest, b':q!\r')
                    guest.expect(b'xsh> ', start=dirty_start, timeout=45)
                finally:
                    (output / 'interactive.log').write_bytes(bytes(guest.output[start:]))
                transcript = bytes(guest.output[start:])
                if not re.search(rb'\[wait\] pid=\d+ kind=exited code=0', transcript):
                    raise AssertionError('Vim did not exit normally after discarding the failed edit')
                report['checks'].append('terminal_exit_after_failed_save')
                sync_result = command(guest, 'sync', b'xsh> ', timeout=30)
                if b'[files] sync error=' in sync_result:
                    report['checks'].append('same_boot_file_service_reports_sync_error')
                elif b'[files] sync=ok' in sync_result:
                    report['checks'].append('same_boot_file_service_sync_succeeded')
                else:
                    raise AssertionError('file service did not report its sync result')

            transfer(disk, 'export', '/sample', output / 'saved.txt')
            saved = (output / 'saved.txt').read_bytes()
            report['readback_size'] = len(saved)
            report['readback_sha256'] = sha(output / 'saved.txt')
            report['original_preserved'] = saved == original.read_bytes()
            if not args.no_backup and not report['original_preserved']:
                raise AssertionError('original file changed after backup-enabled block write error')
            report['checks'].append('offline_disk_readback')

            with closing(Guest(image, 'vim_block_reboot', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                readback = command(guest, 'cat /sample', b'xsh> ', timeout=60)
                (output / 'guest_readback.log').write_bytes(readback)
                if b'error' in readback.lower() or b'not found' in readback.lower():
                    raise AssertionError('guest could not read the post-failure file')
                if saved and saved not in readback:
                    raise AssertionError('guest and offline file contents differ after reboot')
                report['checks'].append('post_failure_file_read_after_reboot')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)
        report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS Vim block write fault and recovery')


if __name__ == '__main__':
    main()
