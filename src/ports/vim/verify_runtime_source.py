#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compare every packaged Vim runtime file with the locked upstream archive."""
import argparse
import hashlib
import json
from pathlib import Path
import tarfile


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def collect(archive, prefix):
    entries = {}
    for member in archive:
        if not member.name.startswith(prefix) or member.isdir():
            continue
        name = member.name[len(prefix):]
        if not member.isfile() or not name or name in entries:
            raise ValueError('invalid or duplicate runtime archive member')
        data = archive.extractfile(member)
        if data is None:
            raise ValueError('unreadable runtime archive member')
        entries[name] = sha256(data.read())
    return entries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True)
    parser.add_argument('--package', type=Path, required=True)
    args = parser.parse_args()
    lock = json.loads((Path(__file__).parent / 'source_lock.json').read_bytes())
    source_hash = sha256(args.archive.read_bytes())
    if source_hash != lock['codeload_sha256']:
        raise ValueError('Vim source archive differs from lock')
    prefix = 'vim-' + lock['commit'] + '/runtime/'
    with tarfile.open(args.archive) as archive:
        source = collect(archive, prefix)
    with tarfile.open(args.package) as archive:
        packaged = collect(archive, 'payload/usr/share/vim/vim91/')
    if not source or source != packaged:
        missing = len(source.keys() - packaged.keys())
        extra = len(packaged.keys() - source.keys())
        changed = sum(source[k] != packaged[k] for k in source.keys() & packaged.keys())
        raise ValueError(f'runtime mismatch: missing={missing}, extra={extra}, changed={changed}')
    print(json.dumps({'status': 'passed', 'source_sha256': source_hash,
                      'xpk_sha256': sha256(args.package.read_bytes()), 'runtime_files': len(source)}))


if __name__ == '__main__':
    main()
