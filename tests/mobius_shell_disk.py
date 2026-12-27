#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Prepare a fresh FAT32 disk for the standalone Mobius shell guest checks."""
import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'scripts'))
from make_work_disk import create_fat32
from work_disk import transfer

home = PurePosixPath('/Users') / 'Developer'
fixture = {
    'Desktop/Welcome.txt': 'Welcome to Mobius! This file is on the XOS work disk.',
    'Documents/.profile': 'User profile',
    'Documents/archive.notes.txt': 'Multiple dots are preserved.',
    'Documents/Read me.txt': 'A file with spaces in its name.',
    'Documents/README': 'No suffix',
}


def digest(path):
    with path.open('rb') as data:
        return hashlib.file_digest(data, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--shell', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--seed-documents', action='store_true',
                        help='add the documents required by the file and context-menu exercises')
    args = parser.parse_args()
    if args.output.exists() or args.output.is_symlink():
        parser.error('output must be a new work disk')
    expected = digest(args.shell)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=args.output.parent) as td:
        disk = Path(td) / 'work.img'
        create_fat32(disk, 512)
        program = '/MOBIUS_DESKTOP.ELF'
        transfer(disk, 'import', program, args.shell)
        exported = Path(td) / 'shell.elf'
        transfer(disk, 'export', program, exported)
        if digest(exported) != expected or digest(args.shell) != expected:
            raise ValueError('shell changed during disk creation')
        if args.seed_documents:
            for directory in (home.parent, home, home / 'Desktop', home / 'Documents'):
                transfer(disk, 'mkdir', str(directory))
            source = Path(td) / 'fixture'
            for relative, text in fixture.items():
                source.write_bytes((text + '\n').encode())
                transfer(disk, 'import', str(home / relative), source)
        os.link(disk, args.output)
    print('Mobius shell', expected, 'work disk', digest(args.output))


if __name__ == '__main__':
    main()
