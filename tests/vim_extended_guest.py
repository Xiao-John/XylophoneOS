#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Test Vim vimrc/temp files, UTF-8, regexp timeouts, and real FAT exhaustion."""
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
from xypm_image import Disk


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def success(result, expected=()):
    if b'kind=exited code=0' not in result:
        raise AssertionError('guest command did not exit successfully')
    if any(value not in result for value in expected):
        raise AssertionError('guest command did not emit its expected marker')
    if any(value in result for value in (b'E483:', b'E79:', b'Cannot fork')):
        raise AssertionError('vimrc startup or wildcard expansion failed')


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
        'scope': 'vimrc/temp, UTF-8 interactive editing, regex timeout and FAT no-space',
        'image_sha256': sha(image),
        'terminal_sha256': sha(terminal),
        'vim_sha256': sha(args.vim),
        'terminfo_sha256': sha(args.terminfo),
        'checks': [],
    }
    try:
        fixtures = {
            'vimrc': "let g:vimrc_loaded = 42\nset encoding=utf-8\n"
                     "set runtimepath^=/usr/share/vim\nset packpath^=/usr/share/vim\n",
            'plugin': "let g:plugin_loaded = 17\n",
            'initial': "initial\n",
            'cursor_initial': "tail\n",
            'check_temp': (
                "if get(g:, 'vimrc_loaded', 0) != 42 | cquit 1 | endif\n"
                "if get(g:, 'plugin_loaded', 0) != 17 | cquit 2 | endif\n"
                "let n = tempname()\n"
                "if empty(n) || n !~# '^/tmp/' | cquit 3 | endif\n"
                "let n2 = tempname()\n"
                "if empty(n2) || n ==# n2 | cquit 4 | endif\n"
                "if writefile(['temp data'], n) != 0 | cquit 5 | endif\n"
                "if writefile(['second'], n2) != 0 | cquit 6 | endif\n"
                "if readfile(n) !=# ['temp data'] || readfile(n2) !=# ['second'] | cquit 7 | endif\n"
                "if delete(n) != 0 || delete(n2) != 0 | cquit 8 | endif\n"
                "if writefile([n], '/temp_result') != 0 | cquit 9 | endif\n"
                "qall!\n"
            ),
            'check_utf8': (
                "if get(g:, 'vimrc_loaded', 0) != 42 | cquit 1 | endif\n"
                "if get(g:, 'plugin_loaded', 0) != 17 | cquit 2 | endif\n"
                "if getline(1) !=# '中éinitial' | cquit 3 | endif\n"
                "if strdisplaywidth('中é') != 3 | cquit 4 | endif\n"
                "if strchars('中é') != 3 | cquit 5 | endif\n"
                "qall!\n"
            ),
            'check_cursor': (
                "if getline(1) !=# '中🙂tail' | cquit 1 | endif\n"
                "if strdisplaywidth('中🙂') != 4 | cquit 2 | endif\n"
                "qall!\n"
            ),
            'check_invalid': (
                "set binary nobackup nowritebackup noswapfile\n"
                "let v:errmsg = ''\n"
                "silent! write! /invalid_copy\n"
                "if v:errmsg !=# '' | cquit 1 | endif\n"
                "echo 'VIM_BINARY_ROUNDTRIP_PASS'\n"
                "qall!\n"
            ),
            'check_regexp': (
                "let patterns = ['\\%#=1^\\(a\\+\\)\\+b$\\|needle', "
                "'\\%#=2^a\\+b$\\|needle']\n"
                "for p in patterns\n"
                "  if match('needle', p) != 0 | cquit 10 | endif\n"
                "  call setline(1, repeat('a', 10000))\n"
                "  if line('$') < 2 | call append(1, 'needle') | endif\n"
                "  call cursor(1, 1)\n"
                "  if search(p, 'W', 0, 1) != 0 | cquit 11 | endif\n"
                "  call setline(1, 'aaa')\n"
                "  call cursor(1, 1)\n"
                "  if search(p, 'W', 0, 5000) != 2 | cquit 12 | endif\n"
                "endfor\n"
                "function! VimNestedTimeout() abort\n"
                "  let g:inner_match = search('\\%#=2^a\\+b$\\|needle', 'nW', 0, 1)\n"
                "  return 0\n"
                "endfunction\n"
                "call setline(1, ['start', 'end', repeat('a', 10000), 'needle'])\n"
                "call cursor(1, 1)\n"
                "let g:inner_match = -1\n"
                "let pair = searchpair('start', '', 'end', 'W', 'VimNestedTimeout()', 0, 5000)\n"
                "if pair != 2 || g:inner_match != 4 | cquit 13 | endif\n"
                "echo 'VIM_REGEXP_TIMEOUTS_PASS'\n"
                "qall!\n"
            ),
            'check_full': (
                "set nobackup nowritebackup noswapfile\n"
                "call setline(1, repeat('X', 200000))\n"
                "let v:errmsg = ''\n"
                "silent! write! /target\n"
                "if v:errmsg !~# 'E514:' | cquit 10 | endif\n"
                "if !&modified | cquit 11 | endif\n"
                "let saved_error = v:errmsg\n"
                "if tempname() !=# '' | cquit 12 | endif\n"
                "echo 'VIM_WRITE_FAILED:' . saved_error . ':TEMP_UNAVAILABLE'\n"
                "qall!\n"
            ),
            'check_full_existing': (
                "set writebackup backup noswapfile\n"
                "call setline(1, repeat('X', 200000))\n"
                "let v:errmsg = ''\n"
                "silent! write\n"
                "if v:errmsg !~# 'E514:' | cquit 10 | endif\n"
                "if !&modified | cquit 11 | endif\n"
                "echo 'VIM_EXISTING_WRITE_FAILED:' . v:errmsg\n"
                "qall!\n"
            ),
            'check_retained': (
                "if readfile('/victim') !=# ['existing file data'] | cquit 1 | endif\n"
                "if readfile('/sentinel') !=# ['original data'] | cquit 2 | endif\n"
                "echo 'VIM_RETAINED_FILES_PASS'\n"
                "qall!\n"
            ),
            'sentinel': "original data\n",
            'victim': "existing file data\n",
        }
        for name, content in fixtures.items():
            (output / name).write_text(content, encoding='utf-8')
        (output / 'invalid_bytes').write_bytes(b'valid\xff\x00\r\nend\x80\n')

        with tempfile.TemporaryDirectory(prefix='xos-vim-extended-') as folder:
            folder = Path(folder)
            disk = folder / 'work.img'
            create_fat32(disk, 512)
            for directory in ('/bin', '/tmp', '/usr', '/usr/share', '/usr/share/vim',
                              '/usr/share/vim/plugin', '/usr/local', '/usr/local/share',
                              '/usr/local/share/terminfo', '/usr/local/share/terminfo/x'):
                transfer(disk, 'mkdir', directory)
            paths = [
                ('/vim', args.vim), ('/bin/terminal.elf', terminal),
                ('/usr/local/share/terminfo/x/xterm', args.terminfo),
                ('/usr/share/vim/plugin/test.vim', output / 'plugin'),
                ('/sample', output / 'initial'),
                ('/cursor', output / 'cursor_initial'),
                ('/invalid', output / 'invalid_bytes'),
            ]
            paths.extend(('/' + name + ('.vim' if name.startswith('check_') else ''), output / name)
                         for name in ('vimrc', 'check_temp', 'check_utf8', 'check_cursor', 'check_invalid', 'check_regexp', 'check_full',
                                      'check_full_existing', 'check_retained', 'sentinel', 'victim'))
            for destination, source in paths:
                transfer(disk, 'import', destination, source)

            with closing(Guest(image, 'vim_extended', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -u /vimrc -i NONE -n -es -V1 -S /check_temp.vim',
                                 b'kind=exited code=', timeout=60)
                (output / 'temp.log').write_bytes(result)
                success(result)
                report['checks'].append('vimrc_plugin_and_tempfile')
                first = command(guest, 'cat /temp_result', b'/tmp/', timeout=30)
                first_match = re.search(rb'/tmp/v[0-9]+/[0-9]+', first)
                if first_match is None:
                    raise AssertionError('first temporary path has an unexpected format')
                result = command(guest, 'exec-file /vim -u /vimrc -i NONE -n -es -V1 -S /check_temp.vim',
                                 b'kind=exited code=', timeout=60)
                (output / 'temp_second.log').write_bytes(result)
                success(result)
                second = command(guest, 'cat /temp_result', b'/tmp/', timeout=30)
                second_match = re.search(rb'/tmp/v[0-9]+/[0-9]+', second)
                if second_match is None or first_match.group(0).rsplit(b'/', 1)[0] == second_match.group(0).rsplit(b'/', 1)[0]:
                    raise AssertionError('separate Vim processes did not use distinct temporary directories')
                temporary_names = [first_match.group(0).decode(), second_match.group(0).decode()]
                report['checks'].append('separate_vim_processes_use_distinct_temp_directories')
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /check_regexp.vim',
                                 b'kind=exited code=', timeout=60)
                (output / 'regexp.log').write_bytes(result)
                success(result, (b'VIM_REGEXP_TIMEOUTS_PASS',))
                report['checks'].append('backtracking_and_nfa_timed_search')
                report['checks'].append('nested_search_preserves_outer_timeout')
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -b -es -V1 -S /check_invalid.vim /invalid',
                                 b'kind=exited code=', timeout=60)
                (output / 'invalid.log').write_bytes(result)
                success(result, (b'VIM_BINARY_ROUNDTRIP_PASS',))
                report['checks'].append('invalid_utf8_binary_save')

                start = len(guest.output)
                send_bytes(guest, b'tty-run /vim -u /vimrc -i NONE -n /sample\r')
                try:
                    guest.expect(b'\x1b[23;1H', start=start, timeout=45)
                    send_bytes(guest, b'gg0i' + '中é'.encode())
                    guest.expect('中'.encode(), start=start, timeout=45)
                    time.sleep(0.3)
                    send_bytes(guest, b'\x1b')
                    time.sleep(1)
                    send_bytes(guest, b':wq\r')
                    guest.expect(b'xsh> ', start=start, timeout=45)
                finally:
                    (output / 'utf8_interactive.log').write_bytes(bytes(guest.output[start:]))
                transcript = bytes(guest.output[start:])
                if (b'written' not in transcript or b'\x1b[?1049l' not in transcript
                        or not re.search(rb'\[wait\] pid=\d+ kind=exited code=0', transcript)):
                    raise AssertionError('UTF-8 interactive save or terminal restore failed')
                report['checks'].append('utf8_terminal_edit_save')

                start = len(guest.output)
                send_bytes(guest, b'tty-run /vim -u /vimrc -i NONE -n /cursor\r')
                try:
                    guest.expect(b'\x1b[23;1H', start=start, timeout=45)
                    send_bytes(guest, b'gg0i' + '中文🙂'.encode())
                    guest.expect('🙂'.encode(), start=start, timeout=45)
                    send_bytes(guest, b'\x1b')
                    time.sleep(1)
                    send_bytes(guest, b'hx:wq\r')
                    guest.expect(b'xsh> ', start=start, timeout=45)
                finally:
                    (output / 'utf8_cursor.log').write_bytes(bytes(guest.output[start:]))
                transcript = bytes(guest.output[start:])
                if (b'written' not in transcript or b'\x1b[?1049l' not in transcript
                        or not re.search(rb'\[wait\] pid=\d+ kind=exited code=0', transcript)):
                    raise AssertionError('UTF-8 cursor edit or terminal restore failed')
                report['checks'].append('utf8_cursor_move_delete_save')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)

            temp_result = output / 'temp_result'
            transfer(disk, 'export', '/temp_result', temp_result)
            if temp_result.read_text().strip() != temporary_names[-1]:
                raise AssertionError('temporary path readback differs from the guest')
            with Disk(disk, folder, read_only=True) as fs:
                for temp_name in temporary_names:
                    if fs.info(str(Path(temp_name).parent)) is not None:
                        raise AssertionError('Vim did not remove its temporary directory on exit')
            report['checks'].append('temp_directory_cleanup')

            with closing(Guest(image, 'vim_extended_reboot', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -u /vimrc -i NONE -n -es -V1 -S /check_utf8.vim /sample',
                                 b'kind=exited code=', timeout=60)
                (output / 'utf8_readback.log').write_bytes(result)
                success(result)
                report['checks'].append('utf8_cold_boot_width_and_contents')
                result = command(guest, 'exec-file /vim -u /vimrc -i NONE -n -es -V1 -S /check_cursor.vim /cursor',
                                 b'kind=exited code=', timeout=60)
                (output / 'cursor_readback.log').write_bytes(result)
                success(result)
                report['checks'].append('utf8_cursor_delete_cold_boot_readback')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)
            saved = output / 'saved.txt'
            transfer(disk, 'export', '/sample', saved)
            if saved.read_bytes() != '中éinitial\n'.encode():
                raise AssertionError('UTF-8 file bytes differ after reboot')
            report['checks'].append('utf8_offline_readback')
            transfer(disk, 'export', '/invalid_copy', output / 'invalid_copy')
            if (output / 'invalid_copy').read_bytes() != (output / 'invalid_bytes').read_bytes():
                raise AssertionError('binary file bytes changed during Vim save')
            report['checks'].append('invalid_utf8_and_nul_offline_readback')

            with Disk(disk, folder) as fs:
                free = fs.command('free')
                available, cluster = int(free[1]), int(free[2])
                filler = folder / 'filler'
                with filler.open('wb') as stream:
                    stream.truncate(available - 8 * cluster)
                fs.command('import', '/filler', filler)
                remaining = int(fs.command('free')[1])
                if remaining != 8 * cluster:
                    raise AssertionError('could not create the intended no-space disk condition')
                report['full_disk_free_bytes'] = remaining

            with closing(Guest(image, 'vim_no_space', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /check_full_existing.vim /victim',
                                 b'kind=exited code=', timeout=120)
                (output / 'no_space_existing.log').write_bytes(result)
                success(result, (b'VIM_EXISTING_WRITE_FAILED:', b'E514:'))
                report['checks'].append('fat_no_space_existing_file_reported_and_buffer_modified')
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /check_full.vim',
                                 b'kind=exited code=', timeout=120)
                (output / 'no_space.log').write_bytes(result)
                success(result, (b'VIM_WRITE_FAILED:', b'E514:', b'TEMP_UNAVAILABLE'))
                report['checks'].append('fat_no_space_reported_and_buffer_modified')
                report['checks'].append('fat_no_space_temp_creation_rejected')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)
            with closing(Guest(image, 'vim_no_space_reboot', iso=True, work_disk=disk, log_dir=output)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /check_retained.vim',
                                 b'kind=exited code=', timeout=60)
                (output / 'no_space_readback.log').write_bytes(result)
                success(result, (b'VIM_RETAINED_FILES_PASS',))
                report['checks'].append('fat_no_space_original_files_read_after_reboot')
                command(guest, 'sync', b'[files] sync=ok', timeout=30)
            transfer(disk, 'export', '/victim', output / 'victim_after')
            if (output / 'victim_after').read_text() != 'existing file data\n':
                raise AssertionError('original file was not preserved after the failed backup-enabled save')
            report['checks'].append('fat_no_space_original_file_preserved_with_backup')
            transfer(disk, 'export', '/sentinel', output / 'sentinel_after')
            if (output / 'sentinel_after').read_text() != 'original data\n':
                raise AssertionError('unrelated file changed during no-space write')
            report['checks'].append('fat_no_space_unrelated_file_preserved')
        report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS Vim extended guest cases')


if __name__ == '__main__':
    main()
