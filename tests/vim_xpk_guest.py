#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install and verify the complete Vim runtime XPK with guest xypm."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import sys
import tempfile

from native_tls_guest import Guest, boot, command, create_fat32, sha
from xypm_format import load_json, verify_package
from xypm_image import Disk, query_image


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'vim', 'xypm', 'profile', 'package', 'output'):
        p.add_argument('--' + name, type=Path, required=True)
    a = p.parse_args()
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    verified = verify_package(a.package, load_json(a.profile))
    manifest = verified['manifest']
    report = {'status': 'failed', 'checks': [], 'package_sha256': verified['sha256'],
              'vim_sha256': sha(a.vim), 'xypm_sha256': sha(a.xypm),
              'image_sha256': sha(a.system / 'xos-install.iso'), 'profile_sha256': sha(a.profile),
              'test_sha256': sha(Path(__file__)), 'file_count': len(manifest['files'])}
    try:
        with tempfile.TemporaryDirectory(prefix='xos-vim-xpk-guest-') as tmp:
            tmp = Path(tmp)
            disk = tmp / 'work.img'
            create_fat32(disk, 512)
            script = out / 'runtime.vim'
            script.write_text("if $VIMRUNTIME !=# '/usr/share/vim/vim91' | cquit 11 | endif\n"
                "if !filereadable($VIMRUNTIME . '/lang/menu_chinese(taiwan)_taiwan.950.vim') | cquit 12 | endif\n"
                "if !filereadable($VIMRUNTIME . '/lang/menu_chinese(gb)_gb.936.vim') | cquit 13 | endif\n"
                "syntax on\nset filetype=python\nif !exists('b:current_syntax') || b:current_syntax !=# 'python' | cquit 14 | endif\n"
                "help undo\nif &buftype !=# 'help' | cquit 15 | endif\n"
                "echo 'XPK_RUNTIME_PASS'\nqall!\n")
            with closing(Disk(disk, tmp)) as d:
                for directory in ('/usr', '/usr/bin', '/tmp'):
                    d.command('mkdir', directory)
                for dest, source in (('/usr/bin/xypm', a.xypm), ('/vim', a.vim),
                                     ('/runtime.xpk', a.package), ('/runtime.vim', script)):
                    d.command('import', dest, source)
                d.command('sync')
            with closing(Guest(a.system / 'xos-install.iso', 'vim_xpk_install', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                command(guest, 'audio stop', b'xsh> ')
                print('guest installing full runtime', flush=True)
                result = command(guest, 'maint-run /usr/bin/xypm install /runtime.xpk --sha256 ' + verified['sha256'],
                                 b'xsh> ', timeout=3600)
                (out / 'install.log').write_bytes(result)
                if b'maintenance: completed' not in result or b'committed transaction cleaned' not in result:
                    raise AssertionError('installation failed: ' + repr(result[-2500:]))
                report['checks'].append('guest_xypm_install_and_transaction_cleanup')
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /runtime.vim',
                                 b'kind=exited code=', timeout=180)
                (out / 'runtime.log').write_bytes(result)
                if b'XPK_RUNTIME_PASS' not in result or b'kind=exited code=0' not in result:
                    raise AssertionError('installed runtime failed: ' + repr(result[-2500:]))
                report['checks'].append('vim_uses_installed_runtime_help_syntax_and_parenthesized_files')
                command(guest, 'sync', b'[files] sync=ok', timeout=60)
            print('verifying installed files and database offline', flush=True)
            result = query_image(disk, load_json(a.profile), 'verify-installed')
            if result['files'] != len(manifest['files']):
                raise AssertionError('installed database file count mismatch')
            with closing(Disk(disk, tmp, read_only=True)) as d:
                db = json.loads(d.export('/var/lib/xypm/db.json').read_bytes())
                item = db['packages'].get(manifest['id'])
                if item is None or item['sha256'] != verified['sha256']:
                    raise AssertionError('installed database package digest mismatch')
                for entry in manifest['files']:
                    path = d.export('/' + entry['path'])
                    if sha(path) != entry['sha256']:
                        raise AssertionError('installed file hash mismatch: ' + entry['path'])
                    path.unlink()
                (out / 'db.json').write_text(json.dumps(db, indent=2) + '\n')
            report['checks'].append('offline_database_and_every_payload_hash')
            with closing(Guest(a.system / 'xos-install.iso', 'vim_xpk_reboot', iso=True, work_disk=disk, log_dir=out)) as guest:
                boot(guest)
                result = command(guest, 'exec-file /usr/bin/xypm info xos.vim-runtime', b'kind=exited code=', timeout=180)
                (out / 'reboot_info.log').write_bytes(result)
                if b'kind=exited code=0' not in result or verified['sha256'].encode() not in result:
                    raise AssertionError('package identity missing after reboot: ' + repr(result[-2500:]))
                result = command(guest, 'exec-file /vim -Nu NONE -i NONE -n -es -V1 -S /runtime.vim',
                                 b'kind=exited code=', timeout=180)
                (out / 'reboot_runtime.log').write_bytes(result)
                if b'XPK_RUNTIME_PASS' not in result or b'kind=exited code=0' not in result:
                    raise AssertionError('runtime missing after reboot')
                report['checks'].append('guest_database_and_runtime_after_restart')
            report['status'] = 'passed_subset'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
