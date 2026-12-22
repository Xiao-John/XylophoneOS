#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the complete upstream Vim runtime and on-disk recovery in XOS."""
import argparse
from contextlib import closing
import hashlib
import json
import subprocess
import sys
from pathlib import Path
import tempfile
import time

from native_tls_guest import Guest, boot, command, create_fat32
from task_smoke import send_bytes
from xypm_image import Disk


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'vim', 'terminfo', 'runtime', 'output'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    files = sorted(p for p in a.runtime.rglob('*') if p.is_file())
    if any(p.is_symlink() for p in a.runtime.rglob('*')):
        raise ValueError('runtime must contain regular files and directories only')
    tree = hashlib.sha256()
    for path in files:
        tree.update(path.relative_to(a.runtime).as_posix().encode() + b'\0' + bytes.fromhex(sha(path)))
    report = {'status': 'failed', 'checks': [], 'runtime_files': len(files),
              'runtime_tree_sha256': tree.hexdigest(), 'vim_sha256': sha(a.vim),
              'system_sha256': sha(a.system / 'xos-install.iso'), 'terminfo_sha256': sha(a.terminfo)}
    fixtures = {
        'vimrc': 'set encoding=utf-8 undofile undodir=/undo directory=/swap swapsync=fsync\n',
        'sample': 'original\n',
        'crash': 'original\n',
        'runtime.vim': "if $VIMRUNTIME !=# '/usr/share/vim/vim91' | cquit 11 | endif\n"
            "if !filereadable($VIMRUNTIME . '/doc/help.txt') | cquit 12 | endif\n"
            "syntax on\nset filetype=python\nif !exists('g:syntax_on') || !exists('b:current_syntax') || b:current_syntax !=# 'python' | cquit 13 | endif\n"
            "help undo\nif &buftype !=# 'help' | cquit 14 | endif\n"
            "echo 'RUNTIME_PASS'\nqall!\n",
        'edit.vim': "call setline(1, 'modified')\nwrite\nqall!\n",
        'undo.vim': "if getline(1) !=# 'modified' | cquit 21 | endif\nundo\n"
            "if getline(1) !=# 'original' | cquit 22 | endif\n"
            "call writefile([getline(1)], '/undo_result')\necho 'UNDO_PASS'\nqall!\n",
        'recover.vim': "if getline(1) !=# 'recovered original' | cquit 31 | endif\n"
            "write\ncall writefile([getline(1)], '/recover_result')\necho 'RECOVER_PASS'\nqall!\n",
    }
    try:
        for name, data in fixtures.items():
            (out / name).write_text(data)
        with tempfile.TemporaryDirectory(prefix='xos-vim-runtime-') as temp:
            temp = Path(temp)
            disk = temp / 'work.img'
            create_fat32(disk, 512)
            installer = Path(__file__).resolve().parents[1] / 'src/ports/vim/install_runtime.py'
            subprocess.run([sys.executable, str(installer), '--build', str(a.runtime.parent),
                            '--disk', str(disk)], check=True)
            with closing(Disk(disk, temp)) as d:
                for directory in ('/bin', '/tmp', '/undo', '/swap', '/usr/local', '/usr/local/share', '/usr/local/share/terminfo',
                                  '/usr/local/share/terminfo/x'):
                    d.command('mkdir', directory)
                for dest, src in [('/vim', a.vim), ('/bin/terminal.elf', a.system / 'user_terminal.image.elf'),
                                  ('/usr/local/share/terminfo/x/xterm', a.terminfo)]:
                    d.command('import', dest, src)
                for name in fixtures:
                    d.command('import', '/' + name, out / name)
                d.command('sync')
            with closing(Disk(disk, temp, read_only=True)) as d:
                for file in files:
                    exported = d.export('/usr/share/vim/vim91/' + file.relative_to(a.runtime).as_posix())
                    if sha(exported) != sha(file):
                        raise AssertionError('runtime disk readback mismatch: ' + str(file))
                    exported.unlink()
            report['checks'].append('complete_runtime_staged_and_read_back')
            with closing(Guest(a.system / 'xos-install.iso', 'vim_runtime', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                for name, cmd, marker in [
                    ('runtime', 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /runtime.vim', b'RUNTIME_PASS'),
                    ('edit', 'exec-file /vim -u /vimrc -i NONE -n -es -V1 -S /edit.vim /sample', b'kind=exited code=0')]:
                    result = command(guest, cmd, b'kind=exited code=', timeout=120)
                    (out / (name + '.log')).write_bytes(result)
                    if marker not in result or b'kind=exited code=0' not in result:
                        raise AssertionError(name + ' failed: ' + repr(result[-2000:]))
                    report['checks'].append(name)
            with closing(Guest(a.system / 'xos-install.iso', 'vim_undo', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -u /vimrc -i NONE -n -es -V1 -S /undo.vim /sample', b'kind=exited code=', timeout=120)
                (out / 'undo.log').write_bytes(result)
                if b'UNDO_PASS' not in result or b'kind=exited code=0' not in result:
                    raise AssertionError('undo failed: ' + repr(result[-2000:]))
                report['checks'].append('persistent_undo_after_restart')
            with closing(Guest(a.system / 'xos-install.iso', 'vim_swap_crash', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                start = len(guest.output)
                send_bytes(guest, b'tty-run /vim -u /vimrc -i NONE /crash\r')
                guest.expect(b'\x1b[23;1H', start=start, timeout=60)
                send_bytes(guest, b'gg0irecovered ')
                time.sleep(1)
                send_bytes(guest, b'\x1b')
                time.sleep(0.5)
                send_bytes(guest, b":call writefile([swapname('%')], '/swap_path')\r")
                time.sleep(0.5)
                send_bytes(guest, b':preserve\r')
                guest.expect(b'File preserved', start=start, timeout=60)
                (out / 'swap_interactive.log').write_bytes(bytes(guest.output[start:]))
                # Terminate QEMU while Vim is still open; do not run Vim cleanup.
            with closing(Disk(disk, temp, read_only=True)) as d:
                swap_path = d.export('/swap_path').read_text().strip()
                if not swap_path.startswith('/swap/') or d.info(swap_path) is None:
                    raise AssertionError('swap file missing after interruption: ' + swap_path)
                if d.export('/crash').read_bytes() != b'original\n':
                    raise AssertionError('unsaved edits unexpectedly reached original file')
                swap_bytes = d.export(swap_path).read_bytes()
                (out / 'captured_swap').write_bytes(swap_bytes)
                report['swap_size'] = len(swap_bytes)
                report['swap_path'] = swap_path
                report['checks'].append('swap_survives_qemu_termination')
            with closing(Guest(a.system / 'xos-install.iso', 'vim_swap_recovery', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -u /vimrc -i NONE -es -V1 -r /crash -S /recover.vim', b'kind=exited code=', timeout=120)
                (out / 'recover.log').write_bytes(result)
                if b'RECOVER_PASS' not in result or b'kind=exited code=0' not in result:
                    raise AssertionError('swap recovery failed: ' + repr(result[-2000:]))
                report['checks'].append('swap_recovery_after_qemu_termination')
            with closing(Guest(a.system / 'xos-install.iso', 'vim_recovery_readback', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                result = command(guest, 'cat /crash', b'recovered original', timeout=60)
                (out / 'recovery_readback.log').write_bytes(result)
                report['checks'].append('recovered_file_saved_and_read_after_restart')
            with closing(Disk(disk, temp, read_only=True)) as d:
                if d.export('/crash').read_bytes() != b'recovered original\n':
                    raise AssertionError('recovered file disk readback mismatch')
                if d.export('/undo_result').read_bytes() != b'original\n' or d.export('/recover_result').read_bytes() != b'recovered original\n':
                    raise AssertionError('disk readback mismatch')
                report['checks'].append('undo_and_recovery_disk_readback')
            report['status'] = 'passed_subset'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
