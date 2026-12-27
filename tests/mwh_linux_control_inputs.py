#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify Ubuntu reference packages and prepare the shared Linux boot inputs."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tarfile
import urllib.request

from mwh_process_linux_control import kernel_sha, busybox_sha, require, sha

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'scripts'))
from release_inputs import canonical_relative

lock_path = root / 'tests/fixtures/mwh/linux_control_inputs.json'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def tools(packages, group, fetch=False):
    """Select regular members without installing packages or following archive links."""
    lock = json.loads(lock_path.read_bytes())
    require(lock['version'] == 1 and lock['profile'] == 'ubuntu_jammy_amd64_controls'
            and group in ('boot', 'xvfb'), 'unexpected Linux control profile')
    files = {}
    for name, record in lock[group].items():
        relative = canonical_relative(record['path'])
        package = packages / relative.name
        size = record['bytes']
        require(0 < size <= 16 * 1024 * 1024, 'bad control package size')
        if fetch and not package.exists():
            package.parent.mkdir(parents=True, exist_ok=True)
            with urllib.request.urlopen(lock['origin'] + str(relative), timeout=90) as response:
                data = response.read(size + 1)
            require(len(data) == size and digest(data) == record['sha256'], 'changed download: ' + name)
            with package.open('xb') as stream:
                stream.write(data)
        require(package.is_file() and package.stat().st_size == size and sha(package) == record['sha256'],
                'missing or changed control package: ' + name)
        compressed = subprocess.check_output(['ar', 'p', package, 'data.tar.zst'])
        data = subprocess.check_output(['zstd', '-dc'], input=compressed)
        members = {src: dst for dst, src in record['members'].items()}
        tree = record.get('tree')
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            notice = archive.getmember('./usr/share/doc/' + name + '/copyright')
            require(notice.isreg() and digest(archive.extractfile(notice).read()) == record['copyright_sha256'],
                    'changed Ubuntu copyright: ' + name)
            for member in archive:
                if not member.isreg():
                    continue
                source = member.name.removeprefix('./')
                if tree and source.startswith(tree + '/'):
                    target = source
                elif source in members:
                    target = members.pop(source)
                else:
                    continue
                canonical_relative(target)
                require(target not in files, 'duplicate control member: ' + target)
                files[target] = archive.extractfile(member).read()
        require(not members, 'missing members: ' + name)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--packages', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--with-x11', action='store_true', help='also verify the Xvfb reference dependencies')
    parser.add_argument('--fetch', action='store_true', help='download missing locked packages')
    args = parser.parse_args()
    files = tools(args.packages, 'boot', args.fetch)
    require(digest(files['busybox']) == busybox_sha and digest(files['vmlinuz']) == kernel_sha,
            'incorrect kernel or BusyBox')
    if args.with_x11:
        x11 = tools(args.packages, 'xvfb', args.fetch)
        print('Verified Xvfb reference members', len(x11))
    args.output.mkdir(parents=True, exist_ok=False)
    for name, data in files.items():
        (args.output / name).write_bytes(data)
    print('Verified Ubuntu kernel and BusyBox')


if __name__ == '__main__':
    main()
