#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install one Vim XPK and exercise its terminal session and runtime in XOS."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import tempfile
import time

from native_tls_guest import Guest, boot, command, create_fat32, sha
from task_smoke import send_bytes
from xypm_format import load_json, verify_package
from xypm_image import Disk, query_image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'xypm', 'profile', 'package', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    package = verify_package(args.package, load_json(args.profile))
    manifest = package['manifest']
    if (manifest['id'] != 'thirdparty.vim' or manifest['runtime_dependencies']
            or set(manifest['required_features']) != {'stdio', 'heap', 'file_io', 'directories', 'static_tls'}):
        raise ValueError('expected independently installable Vim package with its runtime features')
    report = {'status': 'failed', 'checks': [], 'package_sha256': package['sha256'],
              'system_sha256': sha(args.system / 'xos-install.iso'), 'xypm_sha256': sha(args.xypm),
              'profile_sha256': sha(args.profile), 'test_sha256': sha(Path(__file__)),
              'file_count': len(manifest['files'])}
    try:
        with tempfile.TemporaryDirectory(prefix='xos-vim-release-') as folder:
            folder = Path(folder)
            disk = folder / 'work.img'
            create_fat32(disk, 512)
            (out / 'sample').write_bytes(b'initial\n')
            (out / 'check.vim').write_text("if getline(1) !=# 'HELLOinitial' | cquit 21 | endif\n"
                "if $VIMRUNTIME !=# '/usr/share/vim/vim91' | cquit 22 | endif\n"
                "if !filereadable($VIMRUNTIME . '/lang/menu_chinese(taiwan)_taiwan.950.vim') | cquit 23 | endif\n"
                "syntax on\nset filetype=python\nif !exists('b:current_syntax') || b:current_syntax !=# 'python' | cquit 24 | endif\n"
                "help undo\nif &buftype !=# 'help' | cquit 25 | endif\n"
                "echo 'VIM_PACKAGE_PASS'\nqall!\n")
            with closing(Disk(disk, folder)) as fat:
                for directory in ('/usr', '/usr/bin', '/tmp'):
                    fat.command('mkdir', directory)
                for destination, source in (('/usr/bin/xypm', args.xypm), ('/vim.xpk', args.package),
                                             ('/sample', out / 'sample'), ('/check.vim', out / 'check.vim')):
                    fat.command('import', destination, source)
                fat.command('sync')
            with closing(Guest(args.system / 'xos-install.iso', 'vim_release_install', iso=True,
                               work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                command(guest, 'audio stop', b'xsh> ')
                print('Installing full Vim XPK in guest', flush=True)
                row = command(guest, 'maint-run /usr/bin/xypm install /vim.xpk --sha256 ' + package['sha256'],
                              b'xsh> ', timeout=3600)
                (out / 'install.log').write_bytes(row)
                if b'maintenance: completed' not in row or b'committed transaction cleaned' not in row:
                    raise AssertionError('install failed: ' + repr(row[-2500:]))
                report['checks'].append('guest_install_and_transaction_cleanup')
                row = command(guest, 'exec-file /usr/bin/vim --version', b'kind=exited code=', timeout=180)
                (out / 'version.log').write_bytes(row)
                if b'Modified by XylophoneOS' not in row or b'kind=exited code=0' not in row:
                    raise AssertionError('Vim version does not disclose modifications')
                start = len(guest.output)
                send_bytes(guest, b'tty-run /usr/bin/vim -Nu NONE -i NONE -n\r')
                guest.expect(b'Modified by XylophoneOS', start=start, timeout=120)
                send_bytes(guest, b':q\r')
                guest.expect(b'xsh> ', start=start, timeout=120)
                (out / 'intro.log').write_bytes(bytes(guest.output[start:]))
                report['checks'].append('modification_notice_in_version_and_intro')
                start = len(guest.output)
                send_bytes(guest, b'tty-run /usr/bin/vim -Nu NONE -i NONE -n /sample\r')
                try:
                    guest.expect(b'\x1b[23;1H', start=start, timeout=120)
                    send_bytes(guest, b'gg0iHELLO\x1b')
                    time.sleep(1)
                    confirmation = len(guest.output)
                    send_bytes(guest, b':echo getline(1)\r')
                    guest.expect(b'HELLOinitial', start=confirmation, timeout=120)
                    send_bytes(guest, b':wq\r')
                    guest.expect(b'xsh> ', start=start, timeout=120)
                finally:
                    (out / 'interactive.log').write_bytes(bytes(guest.output[start:]))
                row = bytes(guest.output[start:])
                if b'written' not in row or b'\x1b[?1049l' not in row:
                    raise AssertionError('terminal save or restore failed')
                report['checks'].append('packaged_vim_and_terminfo_interactive_edit_save')
                command(guest, 'sync', b'[files] sync=ok', timeout=60)
            with closing(Guest(args.system / 'xos-install.iso', 'vim_release_reboot', iso=True,
                               work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                row = command(guest, 'exec-file /usr/bin/xypm info thirdparty.vim', b'kind=exited code=', timeout=600)
                (out / 'info.log').write_bytes(row)
                if b'kind=exited code=0' not in row or package['sha256'].encode() not in row:
                    raise AssertionError('database readback failed: ' + repr(row[-2000:]))
                row = command(guest, 'exec-file /usr/bin/vim -Nu NONE -i NONE -n -es -V1 -S /check.vim /sample',
                              b'kind=exited code=', timeout=180)
                (out / 'runtime.log').write_bytes(row)
                if b'kind=exited code=0' not in row or b'VIM_PACKAGE_PASS' not in row:
                    raise AssertionError('runtime readback failed: ' + repr(row[-2000:]))
                report['checks'].append('cold_boot_database_runtime_and_saved_text')
            state = query_image(disk, load_json(args.profile), 'verify-installed')
            if state['files'] != len(manifest['files']):
                raise AssertionError('database ownership count mismatch')
            with closing(Disk(disk, folder, read_only=True)) as fat:
                for entry in manifest['files']:
                    exported = fat.export('/' + entry['path'])
                    if sha(exported) != entry['sha256']:
                        raise AssertionError('installed bytes differ: ' + entry['path'])
                    exported.unlink()
                if fat.export('/sample').read_bytes() != b'HELLOinitial\n':
                    raise AssertionError('saved text differs')
                (out / 'db.json').write_bytes(fat.export('/var/lib/xypm/db.json').read_bytes())
            report['checks'].append('all_payload_and_saved_text_offline_hash_readback')
        report['status'] = 'passed_subset'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
