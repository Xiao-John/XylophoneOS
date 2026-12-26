#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bounded F10 input inventory; explicit files, no application execution."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import struct

MAX_FILES = 128
MAX_BYTES = 512 * 1024 * 1024


def elf_metadata(stream, size):
    stream.seek(0)
    header = stream.read(64)
    if header[:4] != b'\x7fELF':
        return {'format': 'non_elf'}
    if len(header) != 64 or header[4:7] != b'\x02\x01\x01':
        raise ValueError('unsupported or truncated ELF header')
    fields = struct.unpack('<16sHHIQQQIHHHHHH', header)
    _, kind, machine, version, entry, offset, _, _, ehsize, entsize, count, *_ = fields
    if machine != 62 or version != 1 or ehsize != 64 or entsize != 56 or count > 1024:
        raise ValueError('unsupported ELF profile')
    if offset > size or count * entsize > size - offset:
        raise ValueError('ELF program headers outside file')
    interpreter = None
    for index in range(count):
        stream.seek(offset + index * entsize)
        ph = struct.unpack('<IIQQQQQQ', stream.read(56))
        if ph[0] != 3:
            continue
        start, length = ph[2], ph[5]
        if interpreter is not None or not 2 <= length <= 4096 or start > size or length > size-start:
            raise ValueError('invalid PT_INTERP')
        stream.seek(start)
        value = stream.read(length)
        if value[-1:] != b'\0' or b'\0' in value[:-1]:
            raise ValueError('invalid interpreter string')
        interpreter = value[:-1].decode('utf-8', errors='strict')
    return {'format': 'elf64_x86_64', 'type': kind, 'entry': entry,
            'interpreter': interpreter, 'dependency_closure': 'not_collected'}


def identity(st):
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns


def inventory(root, paths, package, version):
    root = Path(root).resolve(strict=True)
    if not 1 <= len(paths) <= MAX_FILES or len(set(paths)) != len(paths):
        raise ValueError('require 1..128 distinct explicit files')
    records = []
    total = 0
    for relative in paths:
        path = Path(relative)
        if path.is_absolute() or '..' in path.parts:
            raise ValueError('input must be a relative path within root')
        resolved = (root / path).resolve(strict=True)
        resolved.relative_to(root)
        fd = os.open(resolved, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
        with os.fdopen(fd, 'rb') as stream:
            before = os.fstat(stream.fileno())
            if not stat.S_ISREG(before.st_mode):
                raise ValueError('input must be a regular file')
            total += before.st_size
            if total > MAX_BYTES:
                raise ValueError('input byte budget exceeded')
            digest = hashlib.sha256()
            remaining = before.st_size
            while remaining:
                data = stream.read(min(1024 * 1024, remaining))
                if not data:
                    raise ValueError('input shrank during capture')
                digest.update(data)
                remaining -= len(data)
            metadata = elf_metadata(stream, before.st_size)
            if identity(before) != identity(os.fstat(stream.fileno())):
                raise ValueError('input changed during capture')
        records.append({'path': path.as_posix(), 'resolved_path': resolved.relative_to(root).as_posix(),
                        'bytes': before.st_size, 'sha256': digest.hexdigest(), **metadata})
    return {'version': 1, 'status': 'input_inventory_only',
            'package': {'name': package, 'version': version, 'provenance': 'operator_supplied'},
            'files': records, 'runtime_observation': 'not_run',
            'dependency_closure': 'not_collected'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, required=True)
    parser.add_argument('--file', action='append', required=True)
    parser.add_argument('--package', required=True)
    parser.add_argument('--package-version', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    report = inventory(args.root, args.file, args.package, args.package_version)
    with args.output.open('x') as output:
        json.dump(report, output, indent=2)
        output.write('\n')


if __name__ == '__main__':
    main()
