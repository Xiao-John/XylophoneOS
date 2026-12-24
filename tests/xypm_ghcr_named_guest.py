# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install catalog packages from their public OCI registries and cold-read the same disk."""
import argparse
from contextlib import closing
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from task_smoke import send_bytes

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))

from build_xypm_ghcr_candidate import verify_bundle, verify_system
from build_glibc_sdk import inputs as glibc_inputs
from glibc_four_ports_guest import run_port
from native_tls_guest import Guest, boot, command, create_fat32, sha, transfer
from xypm_format import load_json, require
from xypm_ghcr_catalog import header, load_catalog
from xypm_sdk_profile import verify_profile

PROFILE = 'xos-x86_64-glibc-four-ports-v1'


def input_identity(args):
    candidate = verify_bundle(args.bundle, args.source_commit, vim_only=args.package == ['vim'])
    for name, path in (('profile.json', args.profile), ('xypm.elf', args.xypm), ('ca.bin', args.ca)):
        require(sha(path) == candidate['files'][name], 'guest input differs from candidate: ' + name)
    require(args.image.resolve() == (args.system / 'xos-install.iso').resolve(),
            'guest must boot the bound system ISO')
    system = verify_system(args.system)
    manifest = load_json(args.system / 'manifest.json')
    catalog = load_catalog(args.catalog) if args.catalog else None
    if args.offline_lifecycle_only:
        require(catalog is None and args.expected is None and
                all(manifest.get(key) is None for key in
                    ('xypm_ghcr_catalog', 'xypm_ghcr_catalog_sha256', 'xypm_ghcr_catalog_header'))
                and 'xypm_ghcr_catalog.hpp' not in system['artifacts'],
                'offline-only qualification must use a system without a public catalog')
    else:
        require(manifest.get('xypm_ghcr_catalog') == catalog
                and manifest.get('xypm_ghcr_catalog_sha256') == sha(args.catalog)
                and manifest.get('xypm_ghcr_catalog_header') == 'xypm_ghcr_catalog.hpp'
                and (args.system / 'xypm_ghcr_catalog.hpp').read_bytes() == header(catalog).encode(),
                'catalog is not the one built into this system')
    sdk = load_json(args.sdk / 'manifest.json')
    require(sdk['inputs'] == glibc_inputs() and sha(args.sdk / 'manifest.json') ==
            candidate['sdk_manifest_sha256'], 'guest SDK differs from current candidate sources')
    profile = load_json(args.profile)
    binding = verify_profile(profile, 'glibc', args.sdk)
    if catalog is not None:
        expected = load_catalog(args.expected) if args.expected else catalog
        for name, item in expected['packages'].items():
            require('xpk_sha256' in item and item['xpk_sha256'] == candidate['files'].get(name + '.xpk'),
                    'expected catalog differs from the actual candidate XPK: ' + name)
        require(sha(args.ca) == catalog['ca_sha256'], 'CA differs from the built catalog')
    return {'schema': 1, 'source_commit': args.source_commit, 'candidate': candidate,
            'system': system, 'sdk_binding': binding, 'catalog_sha256': sha(args.catalog) if catalog else None,
            'expected_catalog_sha256': sha(args.expected or args.catalog) if catalog else None}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('image', 'profile', 'xypm', 'ca', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--catalog', type=Path)
    for name in ('bundle', 'system', 'sdk'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--source-commit', required=True)
    parser.add_argument('--expected', type=Path, help='independently pinned candidate catalog')
    parser.add_argument('--package', action='append', help='only exercise selected names')
    parser.add_argument('--full-lifecycle', action='store_true',
                        help='also qualify each candidate on its own install/recover/remove disk')
    parser.add_argument('--offline-lifecycle-only', action='store_true',
                        help='read-only PR gate; no registry access and never a promotion qualification')
    run_guest(parser.parse_args())


def run_guest(args, *, identity=input_identity, loopback_fixture=False):
    if loopback_fixture:
        require(args.package == ['vim'] and not args.full_lifecycle and
                not args.offline_lifecycle_only, 'fixture requires a separate Vim-only run')
    if args.offline_lifecycle_only:
        if not args.full_lifecycle or args.catalog or args.expected:
            raise ValueError('offline-only gate requires --full-lifecycle and no catalog')
    elif args.catalog is None:
        raise ValueError('--catalog is required for named installation')
    catalog = load_catalog(args.catalog) if args.catalog else None
    expected = load_catalog(args.expected) if args.expected else catalog
    names = args.package or (list(catalog['packages']) if catalog else ['jq', 'lua', 'lz4', 'zstd'])
    if not names or len(names) != len(set(names)):
        raise ValueError('package selection must be nonempty and unique')
    if 'vim' in names and args.package != ['vim']:
        raise ValueError('Vim requires an explicit --package vim and a separate candidate')
    if args.full_lifecycle and set(names) != {'jq', 'lua', 'lz4', 'zstd'}:
        raise ValueError('full lifecycle qualification requires all four packages')
    for name in names:
        if catalog is None:
            continue
        if name not in catalog['packages'] or name not in expected['packages']:
            raise ValueError('package absent from catalogs')
        if catalog['packages'][name]['repository'] != expected['packages'][name]['repository']:
            raise ValueError('package repository differs')
    profile = json.loads(args.profile.read_bytes())
    if profile['id'] != PROFILE or (catalog and sha(args.ca) != catalog['ca_sha256']):
        raise ValueError('profile or CA does not match the acceptance configuration')
    args.output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'image_sha256': sha(args.image),
              'catalog_sha256': sha(args.catalog) if catalog else None,
              'profile': profile['id'], 'profile_sha256': sha(args.profile),
              'xypm_sha256': sha(args.xypm), 'ca_sha256': sha(args.ca), 'packages': {},
              'full_lifecycle': args.full_lifecycle, 'lifecycle': {},
              'qualification_scope': ('vim_loopback_fixture' if loopback_fixture else
                                      'offline_lifecycle_only' if args.offline_lifecycle_only else
                                      'full_lifecycle_and_named_install' if args.full_lifecycle else
                                      'named_install_and_cold_read')}

    def expect_exit(guest, line, markers, timeout=120):
        output = command(guest, line, b'kind=exited code=', timeout=timeout)
        if not all(x in output for x in (b'kind=exited code=0', *markers)):
            raise AssertionError(output)

    try:
        report['inputs_before'] = identity(args)
        if args.full_lifecycle:
            from types import SimpleNamespace
            lifecycle = args.output / 'lifecycle'
            lifecycle.mkdir()
            settings = SimpleNamespace(profile=args.profile, image=args.image, xypm=args.xypm, output=lifecycle)
            for name in names:
                run_port(settings, name, args.bundle / (name + '.xpk'))
                report['lifecycle'][name] = load_json(lifecycle / name / 'report.json')
        if args.offline_lifecycle_only:
            report['inputs_after'] = identity(args)
            require(report['inputs_after'] == report['inputs_before'], 'offline qualification inputs changed')
            report['status'] = 'passed_offline_lifecycle_subset'
            return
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
        report['inputs_after'] = identity(args)
        require(report['inputs_after'] == report['inputs_before'], 'qualification inputs changed during guest execution')
        report['status'] = 'passed_loopback_fixture' if loopback_fixture else 'passed'
    finally:
        (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
