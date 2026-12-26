#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build and run the production application-volume core on offline regular files."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path,
                        help='external directory for temporary host build products')
    parser.add_argument('--region-start', type=int, help='explicit region start in 4096-byte blocks')
    parser.add_argument('--region-blocks', type=int, help='explicit region length in 4096-byte blocks')
    commands = parser.add_subparsers(dest='command', required=True)
    create = commands.add_parser('format', help='exclusively create a new sparse image')
    create.add_argument('image')
    create.add_argument('block_count')
    create.add_argument('uuid', help='32 hexadecimal digits; zero UUID is rejected')
    inspect = commands.add_parser('inspect', help='lock, recover and print checkpoint JSON')
    inspect.add_argument('image')
    commit = commands.add_parser('commit', help='recover and commit one snapshot, without automatic retries')
    commit.add_argument('image')
    commit.add_argument('expected_sequence')
    commit.add_argument('transaction_id')
    commit.add_argument('next_object_id')
    commit.add_argument('snapshot_file', help='regular file, at most 128 KiB')
    file_arguments = {
        'files-init': ['mode'], 'file-create': ['name', 'mode'], 'file-list': [],
        'file-stat': ['name'], 'file-put': ['name', 'offset', 'input'],
        'file-get': ['name', 'offset', 'length', 'output_file'],
        'file-truncate': ['name', 'size'], 'file-chmod': ['name', 'mode'],
        'file-rename': ['before', 'after'], 'file-unlink': ['name'],
    }
    for name, fields in file_arguments.items():
        command = commands.add_parser(name, help='operate on persistent application-volume file objects')
        command.add_argument('image')
        for field in fields:
            command.add_argument(field)
        command.add_argument('--uid', type=int, help='trusted offline principal UID (requires --gid)')
        command.add_argument('--gid', type=int, help='trusted offline principal GID (requires --uid)')
        if name == 'file-rename':
            command.add_argument('--replace', action='store_true')
    args = parser.parse_args()
    arguments = [args.command, args.image]
    if args.command == 'format':
        arguments += [args.block_count, args.uuid]
    elif args.command == 'commit':
        arguments += [args.expected_sequence, args.transaction_id,
                      args.next_object_id, args.snapshot_file]
    elif args.command in file_arguments:
        arguments += [getattr(args, field) for field in file_arguments[args.command]]
        if args.command == 'file-rename' and args.replace:
            arguments += ['--replace']
        if (args.uid is None) != (args.gid is None):
            parser.error('--uid and --gid must be supplied together')
        if args.uid is not None:
            if not 0 <= args.uid <= 0xffffffff or not 0 <= args.gid <= 0xffffffff:
                parser.error('principal is outside u32 range')
            arguments += ['--principal', str(args.uid), str(args.gid)]
    if (args.region_start is None) != (args.region_blocks is None):
        parser.error('--region-start and --region-blocks must be supplied together')
    if args.region_blocks is not None:
        if args.command == 'format' or args.region_start < 0 or args.region_blocks < 3:
            parser.error('region selection is only for an existing regular image and needs at least three blocks')
        arguments += ['--region', str(args.region_start), str(args.region_blocks)]
    try:
        if args.output:
            args.output.mkdir(parents=True, exist_ok=True)
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        if not compiler:
            parser.error('CXX must name a host C++ compiler')
        with tempfile.TemporaryDirectory(prefix='application_volume_', dir=args.output) as temporary:
            binary = Path(temporary) / 'application_volume_image'
            subprocess.run([
                *compiler, '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                '-D_FILE_OFFSET_BITS=64',
                '-I', str(ROOT / 'src/shared/include'),
                '-I', str(ROOT / 'src/user/storage'),
                # Resolve host libc headers first; only XOS-specific headers
                # come from the freestanding user include tree.
                '-idirafter', str(ROOT / 'src/user/include'),
                str(ROOT / 'scripts/application_volume_image.cpp'),
                str(ROOT / 'src/user/storage/application_volume.cpp'),
                str(ROOT / 'src/user/storage/application_files.cpp'),
                '-o', str(binary),
            ], check=True)
            return subprocess.run([str(binary), *arguments], check=False).returncode
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'application_volume_image: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
