#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise two real MU1 builds on one profile, preserving a user's unmanaged file."""
import argparse
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

import mobius_mu1_product_disk as product
from xypm_format import PackageError, canonical, require, sha_file
from xypm_image import Disk, query_image, transact
from xypm_sdk_profile import metadata_snapshot


def inputs(build, packages, kit):
    return {
        'elfs': {'/' + path: build / name for members in product.PRODUCTS.values()
                 for path, name in members.items()},
        'packages': dict(zip(product.PRODUCTS, (packages / (p + '.xpk') for p in ('mobius', 'notes', 'qt_demo')))),
        'kit_sha256': sha_file(kit),
    }


def exercise(folder, profile, before, after, report):
    original = folder / 'original.img'
    installed = product.export_product_disk(original, profile, **before)
    report['install'] = installed
    user = folder / 'user.txt'
    user.write_bytes('Notes owner data · 跨包保留\r\n'.encode())
    path = '/usr/share/xos.notes/user.txt'
    with Disk(original, folder) as fs:
        fs.command('import', path, user)
        fs.command('sync')
    digest = sha_file(original)

    def check_user(disk):
        with Disk(disk, folder, True) as fs:
            require(fs.export(path).read_bytes() == user.read_bytes(), 'unmanaged user data changed')

    def reject(label, selected, exception, message):
        candidate = folder / (label + '.img')
        try:
            product.export_product_disk(candidate, profile, source=original, action='upgrade', **selected)
        except exception as error:
            require(str(error) == message, str(error))
        else:
            raise AssertionError('unexpected export: ' + label)
        require(sha_file(original) == digest and not candidate.exists(), 'failed export changed a disk')
        require(not list(folder.glob('staging_*')), 'staging material retained after failure')
        report['rejected'].append(label)

    check_user(original)
    report['user_sha256'] = sha_file(user)
    notes = '/usr/bin/notes.elf'
    require(sha_file(before['elfs'][notes]) != sha_file(after['elfs'][notes]), 'need two different Notes builds')
    mixed = {**after, 'packages': after['packages'] | {'xos.notes': before['packages']['xos.notes']},
             'elfs': after['elfs'] | {notes: before['elfs'][notes]}}
    reject('mixed_pins', mixed, PackageError, 'Installed image differs from pin: notes')
    reject('wrong_kit', {**after, 'kit_sha256': '0' * 64}, PackageError, 'Unexpected kit manifest')

    def interrupted(source, destination, *args, **kwargs):
        if kwargs.get('package') == after['packages']['xos.notes']:
            # xypm has already completed the Mobius update on the private copy.
            require(source != original and query_image(source, profile, 'info', 'xos.mobius')['sha256']
                    == sha_file(after['packages']['xos.mobius']), 'first update did not finish')
            kwargs['fault_after'] = 1
        return transact(source, destination, *args, **kwargs)

    with patch.object(product, 'transact', interrupted):
        reject('interrupted_second_package', after, RuntimeError, 'injected candidate failure')
    upgraded = folder / 'upgraded.img'
    updated = product.export_product_disk(upgraded, profile, source=original, action='upgrade', **after)
    report['upgrade'] = updated
    require(updated['source_disk_sha256'] == digest, 'input image drift')
    require(all(updated['packages'][key] != installed['packages'][key] for key in product.PRODUCTS),
            'supply a matching replacement for every package')
    check_user(upgraded)
    rolled_back = folder / 'rolled_back.img'
    rollback = product.export_product_disk(rolled_back, profile, source=upgraded, action='upgrade', **before)
    report['rollback'] = rollback
    for name in ('inventory', 'packages', 'elfs', 'controller_pins', 'widgets_kit_sha256'):
        require(rollback[name] == installed[name], 'rollback differs: ' + name)
    check_user(rolled_back)
    removed = folder / 'removed.img'
    report['remove'] = product.export_product_disk(removed, profile, source=rolled_back, action='remove', **before)
    require(query_image(removed, profile)['packages'] == [], 'unexpected packages on removed disk')
    check_user(removed)
    require(sha_file(original) == digest, 'original disk changed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('profile', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    for label in ('original', 'replacement'):
        for name in ('build', 'packages', 'kit-manifest'):
            parser.add_argument('--' + label + '-' + name, type=Path, required=True)
    args = parser.parse_args()
    profile, profile_hash = metadata_snapshot(args.profile)
    before = inputs(args.original_build, args.original_packages, args.original_kit_manifest)
    after = inputs(args.replacement_build, args.replacement_packages, args.replacement_kit_manifest)
    args.output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'profile_sha256': profile_hash, 'runner_sha256': sha_file(Path(__file__)),
              'exporter_sha256': sha_file(Path(product.__file__)), 'rejected': []}
    try:
        with TemporaryDirectory(dir=args.output) as temp:
            exercise(Path(temp), profile, before, after, report)
        report['status'] = 'passed'
    finally:
        (args.output / 'report.json').write_bytes(canonical(report))
    print('PASS install, upgrade, rollback, remove, user data, and three rejected candidate exports')


if __name__ == '__main__':
    main()
