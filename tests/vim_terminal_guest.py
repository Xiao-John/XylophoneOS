#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise Vim's terminal editing and cold-boot readback on a disposable disk."""
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import re
import tempfile
import time

from native_tls_guest import Guest, boot, command, create_fat32, transfer
from task_smoke import send_bytes


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'vim', 'terminfo', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    image = args.system / 'xos-install.iso'
    terminal = args.system / 'user_terminal.image.elf'
    report = {
        'status': 'failed',
        'scope': 'interactive ASCII insertion, save, shell return and cold-boot guest readback',
        'image_sha256': digest(image),
        'terminal_sha256': digest(terminal),
        'vim_sha256': digest(args.vim),
        'terminfo_sha256': digest(args.terminfo),
        'checks': [],
    }
    try:
        initial = output / 'initial.txt'
        initial.write_bytes(b'initial\n')
        verify = output / 'verify.vim'
        verify.write_text(
            "if line('$') != 1 || getline(1) !=# 'HELLOinitial'\n"
            "  cquit 1\n"
            "endif\n"
            "qall!\n"
        )
        with tempfile.TemporaryDirectory(prefix='xos-vim-guest-') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            for directory in ('/bin', '/usr', '/usr/local', '/usr/local/share',
                              '/usr/local/share/terminfo', '/usr/local/share/terminfo/x'):
                transfer(disk, 'mkdir', directory)
            for destination, source in (
                ('/vim', args.vim),
                ('/sample', initial),
                ('/verify.vim', verify),
                ('/bin/terminal.elf', terminal),
                ('/usr/local/share/terminfo/x/xterm', args.terminfo),
            ):
                transfer(disk, 'import', destination, source)

            with closing(Guest(image, 'vim_edit', iso=True, work_disk=disk, log_dir=output)) as guest:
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
                    guest.expect(b'HELLOinitial', start=confirmation_start, timeout=45)
                    send_bytes(guest, b':wq\r')
                    guest.expect(b'xsh> ', start=start, timeout=45)
                finally:
                    (output / 'interactive.log').write_bytes(bytes(guest.output[start:]))
                transcript = bytes(guest.output[start:])
                if (b'-- INSERT --' not in transcript or b'written' not in transcript
                        or not re.search(rb'\[wait\] pid=\d+ kind=exited code=0', transcript)
                        or b'\x1b[?1049l' not in transcript):
                    raise AssertionError('editor exit or terminal restore did not complete')
                report['checks'].append('interactive_insert_save_and_terminal_exit')
                command(guest, 'help', b'Search    /usr/bin:/bin:/', timeout=30)
                report['checks'].append('shell_input_after_terminal_exit')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)

            with closing(Guest(image, 'vim_reboot', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -S /verify.vim /sample',
                                 b'kind=exited code=', timeout=60)
                (output / 'guest_readback.log').write_bytes(result)
                if b'kind=exited code=0' not in result:
                    raise AssertionError('Vim guest readback did not match saved content')
                report['checks'].append('cold_boot_vim_readback')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)

            exported = output / 'saved.txt'
            transfer(disk, 'export', '/sample', exported)
            if exported.read_bytes() != b'HELLOinitial\n':
                raise AssertionError('offline disk content differs from expected bytes')
            report['checks'].append('offline_disk_readback')
        report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS Vim terminal edit, save, cold-boot readback')


if __name__ == '__main__':
    main()
