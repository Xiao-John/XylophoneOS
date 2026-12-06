#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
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
    args = parser.parse_args()
    arguments = [args.command, args.image]
    if args.command == 'format':
        arguments += [args.block_count, args.uuid]
    elif args.command == 'commit':
        arguments += [args.expected_sequence, args.transaction_id,
                      args.next_object_id, args.snapshot_file]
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
                '-o', str(binary),
            ], check=True)
            return subprocess.run([str(binary), *arguments], check=False).returncode
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'application_volume_image: {error}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
