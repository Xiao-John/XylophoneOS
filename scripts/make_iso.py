# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build a minimal BIOS El Torito ISO whose boot image contains boot+loader+kernel."""

import argparse
import os
import struct
import tempfile
from pathlib import Path

SECTOR = 2048
BOOT_LOAD_SEGMENT = 0
BOOT_RBA = 26
BOOT_CATALOG_RBA = 25


def read_small(path, limit, label):
    """The firmware stages are bounded before reading, including changed inputs."""
    with path.open('rb') as stream:
        size = os.fstat(stream.fileno()).st_size
        if size > limit:
            raise SystemExit(f'{label} exceeds its real-mode budget')
        data = stream.read(limit + 1)
        if len(data) > limit or len(data) != size:
            raise SystemExit(f'{label} changed size or exceeds its real-mode budget')
        return data


def both16(value):
    return struct.pack('<H', value) + struct.pack('>H', value)


def both32(value):
    return struct.pack('<I', value) + struct.pack('>I', value)


def record(extent, size, flags, name):
    body = bytearray(33 + len(name) + (len(name) % 2 == 0))
    # length fields are single bytes; refuse records that cannot be encoded
    if len(body) > 255 or len(name) > 255:
        raise SystemExit(f'ISO directory record too long: {name!r}')
    body[0] = len(body)
    body[1] = 0
    body[2:10] = both32(extent)
    body[10:18] = both32(size)
    body[18:25] = bytes((126, 1, 1, 0, 0, 0, 0))
    body[25] = flags
    body[26] = 0
    body[27] = 0
    body[28:32] = both16(1)
    body[32] = len(name)
    body[33:33 + len(name)] = name
    return body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--boot', type=Path, required=True)
    parser.add_argument('--loader', type=Path, required=True)
    parser.add_argument('--kernel', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--file', action='append', default=[],
                        metavar='NAME=PATH', help='add a file to the ISO root')
    parser.add_argument('--loader-slot', type=lambda value: int(value, 0),
                        default=0x1000, help='bytes reserved for the boot loader')
    args = parser.parse_args()
    if not 0 < args.loader_slot <= 0x4000 or args.loader_slot % 512:
        raise SystemExit('loader slot must be sector-aligned and fit below 0xc000')
    boot = read_small(args.boot, 512, 'boot sector')
    loader = read_small(args.loader, args.loader_slot, 'ISO loader')
    kernel_offset = 0x400 + args.loader_slot
    kernel = read_small(args.kernel, 0xA0000 - 0x7C00 - kernel_offset - 1, 'legacy embedded kernel')
    if len(boot) != 512:
        raise SystemExit('boot sector must be exactly 512 bytes')
    if len(loader) > args.loader_slot:
        raise SystemExit('loader exceeds --loader-slot')
    blob = bytearray(kernel_offset + len(kernel))
    blob[0:512] = boot
    blob[0x400:0x400 + len(loader)] = loader
    blob[kernel_offset:] = kernel
    if 0x7C00 + len(blob) >= 0xA0000:
        raise SystemExit('ISO boot image would exceed real-mode memory')
    boot_sectors = (len(blob) + 511) // 512
    boot_blocks = (len(blob) + SECTOR - 1) // SECTOR
    root_lba = BOOT_RBA + boot_blocks
    path_lba = root_lba + 1
    files = []
    seen = set()
    next_lba = path_lba + 2
    for item in args.file:
        if '=' not in item:
            raise SystemExit('--file requires NAME=PATH')
        name, source = item.split('=', 1)
        if not name or name in ('.', '..') or '/' in name or '\\' in name:
            raise SystemExit(f'invalid ISO file name: {name!r}')
        try:
            name.encode('ascii')
        except UnicodeEncodeError as error:
            raise SystemExit(f'ISO file name must be ASCII: {name!r}') from error
        # record() stores name + ';1' in single-byte length fields
        if len(name) > 219:
            raise SystemExit(f'ISO file name too long: {name!r}')
        folded = name.upper()
        if folded in seen:
            raise SystemExit(f'duplicate ISO file name: {name!r}')
        seen.add(folded)
        source = Path(source)
        size = source.stat().st_size
        if size > 0xfffff800:
            raise SystemExit('ISO single-extent file exceeds the 32-bit sector-rounded format')
        blocks = max(1, (size + SECTOR - 1) // SECTOR)
        files.append((name, source, size, next_lba))
        next_lba += blocks
    total = next_lba
    if total > 0xffffffff:
        raise SystemExit('ISO volume exceeds its 32-bit sector format')
    pieces = {}

    pvd = bytearray(SECTOR)
    pvd[0] = 1
    pvd[1:6] = b'CD001'
    pvd[6] = 1
    pvd[8:40] = b'XOS'.ljust(32)
    pvd[40:72] = b'XOS_ISO'.ljust(32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(SECTOR)
    pvd[132:140] = both32(10)
    pvd[140:144] = struct.pack('<I', path_lba)
    pvd[148:152] = struct.pack('>I', path_lba + 1)
    pvd[156:190] = record(root_lba, SECTOR, 2, b'\x00')
    pvd[881] = 1
    pieces[16 * SECTOR] = pvd

    boot_record = bytearray(SECTOR)
    boot_record[0] = 0
    boot_record[1:6] = b'CD001'
    boot_record[6] = 1
    boot_record[7:39] = b'EL TORITO SPECIFICATION'.ljust(32, b'\x00')
    boot_record[71:75] = struct.pack('<I', BOOT_CATALOG_RBA)
    pieces[17 * SECTOR] = boot_record

    term = bytearray(SECTOR)
    term[0] = 255
    term[1:6] = b'CD001'
    term[6] = 1
    pieces[18 * SECTOR] = term

    catalog = bytearray(SECTOR)
    validation = bytearray(32)
    validation[0] = 1
    validation[1] = 0
    validation[4:28] = b'XOS'.ljust(24)
    validation[30:32] = b'\x55\xaa'
    words = struct.unpack('<16H', validation)
    checksum = (-sum(words)) & 0xFFFF
    struct.pack_into('<H', validation, 28, checksum)
    initial = bytearray(32)
    initial[0] = 0x88
    initial[1] = 0
    struct.pack_into('<H', initial, 2, BOOT_LOAD_SEGMENT)
    struct.pack_into('<H', initial, 6, boot_sectors)
    struct.pack_into('<I', initial, 8, BOOT_RBA)
    catalog[0:32] = validation
    catalog[32:64] = initial
    pieces[BOOT_CATALOG_RBA * SECTOR] = catalog

    start = BOOT_RBA * SECTOR
    pieces[start] = blob

    root = bytearray(SECTOR)
    dot = record(root_lba, SECTOR, 2, b'\x00')
    dotdot = record(root_lba, SECTOR, 2, b'\x01')
    pos = 0
    for entry in (dot, dotdot):
        root[pos:pos + len(entry)] = entry
        pos += len(entry)
    for name, source, size, extent in files:
        entry = record(extent, size, 0, (name + ';1').encode('ascii'))
        root[pos:pos + len(entry)] = entry
        pos += len(entry)
    if pos > SECTOR:
        raise SystemExit('ISO root directory exceeds one sector')
    pieces[root_lba * SECTOR] = root

    path = bytearray(SECTOR)
    path[0] = 1
    path[1] = 0
    path[2:6] = struct.pack('<I', root_lba)
    path[6:8] = struct.pack('<H', 1)
    path[8:10] = b'\x00\x00'
    pieces[path_lba * SECTOR] = bytes(path)
    path[2:6] = struct.pack('>I', root_lba)
    path[6:8] = struct.pack('>H', 1)
    pieces[(path_lba + 1) * SECTOR] = path

    args.output.parent.mkdir(parents=True, exist_ok=True)
    destination = args.output.resolve()
    if destination in {path.resolve() for path in (args.boot, args.loader, args.kernel)} or any(
            destination == source.resolve() for _, source, _, _ in files):
        raise SystemExit('ISO output must not replace an input file')
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=args.output.parent, prefix=args.output.name + '.',
                                         suffix='.tmp', delete=False) as output:
            temporary = Path(output.name)
            output.truncate(total * SECTOR)
            for offset, data in pieces.items():
                output.seek(offset)
                output.write(data)
            for name, source, size, extent in files:
                output.seek(extent * SECTOR)
                with source.open('rb') as stream:
                    before = os.fstat(stream.fileno())
                    if before.st_size != size:
                        raise SystemExit(f'ISO input changed size: {name}')
                    remaining = size
                    while remaining:
                        block = stream.read(min(remaining, 1 << 20))
                        if not block:
                            raise SystemExit(f'ISO input truncated: {name}')
                        output.write(block)
                        remaining -= len(block)
                    after = os.fstat(stream.fileno())
                    if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (
                            after.st_size, after.st_mtime_ns, after.st_ctime_ns):
                        raise SystemExit(f'ISO input changed during copy: {name}')
        temporary.replace(args.output)
        temporary = None
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    print(f'ISO {args.output} sectors={total} boot_sectors={boot_sectors} '
          f'boot_bytes={len(blob)} kernel_bytes={len(kernel)}')


if __name__ == '__main__':
    main()
