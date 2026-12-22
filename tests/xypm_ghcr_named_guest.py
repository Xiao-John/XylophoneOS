# SPDX-License-Identifier: Apache-2.0
"""Install catalog packages from their public OCI registries and cold-read the same disk."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import subprocess
import tempfile
import time

from task_smoke import send_bytes

from native_tls_guest import Guest, boot, command, create_fat32, sha, transfer
from xypm_ghcr_catalog import load_catalog

PROFILE = 'xos-x86_64-glibc-four-ports-v1'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('image', 'catalog', 'profile', 'xypm', 'ca', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--expected', type=Path, help='candidate pins expected through a discovery catalog')
    parser.add_argument('--package', action='append', help='only exercise selected names')
    args = parser.parse_args()
    catalog = load_catalog(args.catalog)
    expected = load_catalog(args.expected) if args.expected else catalog
    names = args.package or list(catalog['packages'])
    for name in names:
        if name not in catalog['packages'] or name not in expected['packages']:
            parser.error('package absent from catalogs')
        if catalog['packages'][name]['repository'] != expected['packages'][name]['repository']:
            parser.error('package repository differs')
    profile = json.loads(args.profile.read_bytes())
    if profile['id'] != PROFILE or sha(args.ca) != catalog['ca_sha256']:
        parser.error('profile or CA does not match the acceptance configuration')
    args.output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'image_sha256': sha(args.image), 'catalog_sha256': sha(args.catalog),
              'profile': profile['id'], 'profile_sha256': sha(args.profile),
              'xypm_sha256': sha(args.xypm), 'packages': {}}

    def expect_exit(guest, line, markers, timeout=120):
        output = command(guest, line, b'kind=exited code=', timeout=timeout)
        if not all(x in output for x in (b'kind=exited code=0', *markers)):
            raise AssertionError(output)

    try:
        with tempfile.TemporaryDirectory(prefix='xos-xypm-named-') as folder:
            disk = Path(folder) / 'work.img'
            create_fat32(disk, 512)
            for path in ('/usr', '/usr/bin', '/etc'):
                transfer(disk, 'mkdir', path)
            transfer(disk, 'import', '/usr/bin/xypm', args.xypm)
            transfer(disk, 'import', '/etc/xypm-ca.bin', args.ca)
            if 'vim' in names:
                sample = args.output / 'vim_sample'
                sample.write_bytes(b'initial\n')
                check = args.output / 'vim_check.vim'
                check.write_text("if getline(1) !=# 'HELLOinitial' | cquit 1 | endif\n"
                                 "syntax on\nset filetype=python\n"
                                 "if !exists('b:current_syntax') || b:current_syntax !=# 'python' | cquit 2 | endif\n"
                                 "help undo\nif &buftype !=# 'help' | cquit 3 | endif\n"
                                 "echo 'VIM_PACKAGE_PASS'\nqall!\n")
                transfer(disk, 'import', '/vim_sample', sample)
                transfer(disk, 'import', '/vim_check.vim', check)

            with closing(Guest(args.image, 'install', iso=True, work_disk=disk, network=True,
                               qmp_enabled=False, log_dir=args.output)) as guest:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                boot(guest)
                for name in names:
                    entry = expected['packages'][name]
                    row = command(guest, 'xypm --install ' + name, b'xsh> ', timeout=7200 if name == 'vim' else 1000)
                    markers = (b'XYP_GHCR_TOKEN_OK', b'XYP_GHCR_VERIFIED',
                               f"sha256={entry['xpk_sha256']}".encode(),
                               b'committed transaction cleaned', f'xypm: installed {name}\n'.encode())
                    if 'channel' in catalog['packages'][name]:
                        markers += (f"XYP_GHCR_MANIFEST sha256:{entry['manifest_sha256']}".encode(),)
                    if not all(marker in row for marker in markers):
                        raise AssertionError(row)
                    report['packages'][name] = {**entry, 'installed': True}
                    print(name, 'named installation passed', flush=True)
                command(guest, 'sync', b'[files] sync=ok')

            with closing(Guest(args.image, 'cold', iso=True, work_disk=disk, network=False,
                               qmp_enabled=False, log_dir=args.output)) as guest:
                boot(guest)
                for name, item in report['packages'].items():
                    package_id = 'thirdparty.' + name
                    expect_exit(guest, 'exec-file /usr/bin/xypm info ' + package_id,
                                (f'id: {package_id}\n'.encode(), f"profile: {profile['id']}\n".encode(),
                                 f"sha256: {item['xpk_sha256']}\n".encode()), timeout=600 if name == 'vim' else 120)
                    version_option = '-v' if name == 'lua' else '--version'
                    expect_exit(guest, f'exec-file /usr/bin/{name} {version_option}', ())
                    if name == 'vim':
                        start = len(guest.output)
                        send_bytes(guest, b'tty-run /usr/bin/vim -Nu NONE -i NONE -n /vim_sample\r')
                        guest.expect(b'\x1b[23;1H', start=start, timeout=120)
                        send_bytes(guest, b'gg0iHELLO\x1b')
                        time.sleep(1)
                        confirmation = len(guest.output)
                        send_bytes(guest, b':echo getline(1)\r')
                        guest.expect(b'HELLOinitial', start=confirmation, timeout=120)
                        send_bytes(guest, b':wq\r')
                        guest.expect(b'xsh> ', start=start, timeout=120)
                        row = bytes(guest.output[start:])
                        if b'written' not in row or b'\x1b[?1049l' not in row:
                            raise AssertionError('Vim interactive save or terminal restoration failed')
                    item['cold_boot_verified'] = True
            if 'vim' in names:
                with closing(Guest(args.image, 'vim_readback', iso=True, work_disk=disk, network=False,
                                   qmp_enabled=False, log_dir=args.output)) as guest:
                    boot(guest)
                    expect_exit(guest, 'exec-file /usr/bin/vim -Nu NONE -i NONE -n -V1 -es -S /vim_check.vim /vim_sample',
                                (b'VIM_PACKAGE_PASS',), timeout=180)
            database = args.output / 'db.json'
            transfer(disk, 'export', '/var/lib/xypm/db.json', database)
            state = json.loads(database.read_bytes())
            if state['target_profile'] != profile['id']:
                raise AssertionError('cold disk profile differs')
            for name, item in report['packages'].items():
                record = state['packages']['thirdparty.' + name]
                if record['sha256'] != item['xpk_sha256'] or record['manifest']['id'] != 'thirdparty.' + name:
                    raise AssertionError(f'{name}: installed database identity differs')
        report['status'] = 'passed'
    finally:
        (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
