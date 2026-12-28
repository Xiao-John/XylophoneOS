#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify both official installation images from the same release directory."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from release_version import read_release_version


def sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def inventory(folder, version):
    result = {}
    for arch in ('aarch64', 'x86_64'):
        iso = folder / f'XOS-{version}-{arch}.iso'
        info = iso.with_suffix('.json')
        for member in (iso, info):
            if member.is_symlink() or not member.is_file():
                raise ValueError('missing release member: ' + member.name)
        receipt = json.loads(info.read_bytes())
        if (receipt['version'] != version or receipt['iso_sha256'] != sha256(iso) or
                receipt['iso_bytes'] != iso.stat().st_size):
            raise ValueError('release identity mismatch: ' + iso.name)
        result[arch] = dict(name=iso.name, sha256=receipt['iso_sha256'], receipt_sha256=sha256(info))
    if result['aarch64']['sha256'] == result['x86_64']['sha256']:
        raise ValueError('expected two distinct images')
    return result


def exercise(folder, output):
    version = read_release_version(ROOT / 'VERSION')
    images = inventory(folder, version)
    output.mkdir(parents=True)
    runs = {}

    def test(arch, name, *options):
        script = 'aarch64_iso_guest.py' if arch == 'aarch64' else 'desktop_iso_guest.py'
        directory = output / name
        subprocess.run([sys.executable, '-B', ROOT / 'tests' / script, '--iso', folder / images[arch]['name'],
                        '--output', directory, *options], check=True)
        if '--reject' in options:
            runs[name] = dict(backend='virtio', rejected_unchanged=options[-1])
        else:
            case = json.loads((directory / 'result.json').read_bytes())
            if case['iso_sha256'] != images[arch]['sha256'] or case['version'] != version:
                raise ValueError('guest receipt mismatch: ' + name)
            runs[name] = case

    test('aarch64', 'aarch64')
    test('x86_64', 'x86_64_virtio', '--apps')
    test('x86_64', 'x86_64_ata', '--backend', 'ata', '--chain', '--apps')
    for reason in ('small', 'occupied', 'cancel', 'damaged'):
        test('x86_64', 'x86_64_' + reason, '--reject', reason)
    if images != inventory(folder, version):
        raise ValueError('release inputs changed during qualification')
    result = dict(version=version, images=images, runs=runs)
    (output / 'media.json').write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
    print('PASS', version, 'AArch64 UEFI and x86-64 BIOS guest installation')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--assets', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    exercise(args.assets.resolve(strict=True), args.output.absolute())
