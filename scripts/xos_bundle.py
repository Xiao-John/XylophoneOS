#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build and validate XOSBND1 boot payload containers (docs/contracts/xos_bundle_v1.md)."""
import argparse
import hashlib
import json
import os
import struct
import sys
import tempfile
from pathlib import Path

MAGIC = b'XOSBND1\x00'
VERSION = 1
HEADER_SIZE = 64
ENTRY_SIZE = 64
MAX_MEMBERS = 16
MAX_NAMES = 2048
MAX_TOTAL = 0xfffff800  # sector-rounded ISO single-extent/FAT32 transport
MAX_NAME = 127

TYPE_DASH = 1
TYPE_XYPm = 2
TYPE_DAILY = 3
TYPE_AUX = 4
TYPE_TOOL = 5


class BundleError(ValueError):
    pass


def _sha256(data: bytes) -> bytes:
    return hashlib.sha256(data).digest()


_VALID_TYPES = (TYPE_DASH, TYPE_XYPm, TYPE_DAILY, TYPE_AUX, TYPE_TOOL)
_FORBIDDEN_NAME_BYTES = frozenset(b'\\/:*?"<>|')
_RESERVED_BASES = frozenset(
    ['CON', 'PRN', 'AUX', 'NUL'] +
    [f'COM{i}' for i in range(1, 10)] + [f'LPT{i}' for i in range(1, 10)])


def _check_name(name: str) -> bytes:
    """Validate the name as one FAT filename (install name for type 5)."""
    if not isinstance(name, str):
        raise BundleError(f'name must be a string: {name!r}')
    try:
        raw = name.encode('ascii')
    except UnicodeEncodeError as e:
        raise BundleError(f'name must be ASCII: {name!r}') from e
    if not (1 <= len(raw) <= MAX_NAME):
        raise BundleError(f'name length out of range: {name!r}')
    for b in raw:
        if b < 0x20 or b > 0x7e or b in _FORBIDDEN_NAME_BYTES:
            raise BundleError(f'invalid name byte in {name!r}')
    text = raw.decode('ascii')
    if text in ('.', '..'):
        raise BundleError(f'reserved name: {name!r}')
    if text[-1] in ' .':
        raise BundleError(f'name may not end in dot or space: {name!r}')
    if text.split('.', 1)[0].upper() in _RESERVED_BASES:
        raise BundleError(f'DOS reserved name: {name!r}')
    return raw


def build(members, total_align=4) -> bytes:
    """members: list of (type:int, name:str, data:bytes). Returns container bytes."""
    if not (1 <= len(members) <= MAX_MEMBERS):
        raise BundleError('member_count out of range')
    names = bytearray()
    name_spans = {}
    folded_names = set()
    for typ, name, data in members:
        if type(typ) is not int or typ not in _VALID_TYPES:
            raise BundleError(f'unknown type {typ!r}')
        raw = _check_name(name)
        folded = name.upper()
        if folded in folded_names:
            raise BundleError(f'duplicate name (case-insensitive): {name}')
        if typ == TYPE_TOOL and folded == 'DASH':
            raise BundleError('type 5 name collides with type 1 target: dash')
        if len(data) < 1:
            raise BundleError(f'empty data: {name}')
        if typ in (TYPE_DASH, TYPE_TOOL) and data[:4] != b'\x7fELF':
            raise BundleError(f'type {typ} is not ELF: {name}')
        folded_names.add(folded)
        name_spans[name] = (len(names), len(raw))
        names += raw
    if len(names) > MAX_NAMES:
        raise BundleError('names_bytes exceeds limit')

    types = [m[0] for m in members]
    if types.count(TYPE_DASH) != 1:
        raise BundleError('exactly one dash_elf required')
    if types.count(TYPE_XYPm) > 1 or types.count(TYPE_DAILY) > 1:
        raise BundleError('bootstrap_xypm/daily_tools_xpk at most one')

    header_and_entries = HEADER_SIZE + ENTRY_SIZE * len(members)
    names_off = header_and_entries
    data_start = names_off + len(names)
    head_pad = (-data_start) % total_align
    data_start += head_pad

    entries = []
    cursor = data_start
    blobs = bytearray()
    for typ, name, data in members:
        noff, nlen = name_spans[name]
        digest = _sha256(data)
        entries.append(struct.pack('<IIIIQQ', typ, noff, nlen, 0, cursor, len(data)) + digest)
        blobs += data
        cursor += len(data)
        # keep every subsequent data_off 4-aligned
        gap = (-cursor) % total_align
        if gap:
            blobs += b'\x00' * gap
            cursor += gap

    total = data_start + len(blobs)
    if total > MAX_TOTAL:
        raise BundleError(f'total_bytes {total} exceeds {MAX_TOTAL}')

    header = struct.pack(
        '<8sIIQII16s16s',
        MAGIC, VERSION, len(members), total, len(names),
        0, b'\x00' * 16, b'\x00' * 16,
    )
    assert len(header) == HEADER_SIZE, len(header)
    out = header + b''.join(entries) + bytes(names) + (b'\x00' * head_pad) + bytes(blobs)
    assert len(out) == total
    return out


def build_files(members, destination) -> dict:
    """Write a container from paths with bounded memory and atomic publication.

    The wire layout remains XOSBND1. A member is hashed while copied; the
    directory is filled only after its complete extent has been captured.
    """
    if not 1 <= len(members) <= MAX_MEMBERS:
        raise BundleError('member_count out of range')
    destination = Path(destination)
    names, folded, sources = bytearray(), set(), []
    types = []
    for typ, name, source in members:
        if type(typ) is not int or typ not in _VALID_TYPES:
            raise BundleError(f'unknown type {typ!r}')
        raw = _check_name(name)
        key = name.upper()
        if key in folded or (typ == TYPE_TOOL and key == 'DASH'):
            raise BundleError(f'duplicate or colliding name: {name}')
        folded.add(key)
        types.append(typ)
        source = Path(source)
        if source.resolve() == destination.resolve():
            raise BundleError('bundle output must not replace a member')
        size = source.stat().st_size
        if not 1 <= size <= MAX_TOTAL:
            raise BundleError(f'member size out of range: {name}')
        sources.append((typ, name, source, size, len(names), len(raw)))
        names += raw
    if len(names) > MAX_NAMES or types.count(TYPE_DASH) != 1 or \
            types.count(TYPE_XYPm) > 1 or types.count(TYPE_DAILY) > 1:
        raise BundleError('invalid names size or member roles')
    names_end = HEADER_SIZE + ENTRY_SIZE * len(sources) + len(names)
    cursor = (names_end + 3) & ~3
    extents = []
    for typ, name, source, size, noff, nlen in sources:
        extents.append((typ, name, source, size, noff, nlen, cursor))
        cursor = (cursor + size + 3) & ~3
        if cursor > MAX_TOTAL:
            raise BundleError('total exceeds ISO single-extent transport')
    destination.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=destination.parent, prefix=destination.name + '.',
                                         suffix='.tmp', delete=False) as output:
            temporary = Path(output.name)
            output.truncate(cursor)
            entries = []
            for typ, name, source, size, noff, nlen, offset in extents:
                output.seek(offset)
                digest = hashlib.sha256()
                with source.open('rb') as stream:
                    before = os.fstat(stream.fileno())
                    if before.st_size != size:
                        raise BundleError(f'member changed size: {name}')
                    remaining = size
                    while remaining:
                        block = stream.read(min(remaining, 1 << 20))
                        if not block:
                            raise BundleError(f'member truncated: {name}')
                        output.write(block)
                        digest.update(block)
                        remaining -= len(block)
                    after = os.fstat(stream.fileno())
                    if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (
                            after.st_size, after.st_mtime_ns, after.st_ctime_ns):
                        raise BundleError(f'member changed during copy: {name}')
                entries.append(struct.pack('<IIIIQQ', typ, noff, nlen, 0, offset, size) + digest.digest())
            output.seek(0)
            output.write(struct.pack('<8sIIQII16s16s', MAGIC, VERSION, len(sources), cursor,
                                     len(names), 0, b'\0' * 16, b'\0' * 16))
            output.write(b''.join(entries))
            output.write(names)
        info = parse_file(temporary)
        temporary.replace(destination)
        temporary = None
        return info
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def parse_file(path, **kwargs) -> dict:
    """Validate with bounded positioned reads, including bounded resident memory."""
    with Path(path).open('rb') as stream:
        before = os.fstat(stream.fileno())
        if before.st_size < HEADER_SIZE:
            raise BundleError('truncated header')
        if before.st_size > MAX_TOTAL:
            raise BundleError('total exceeds ISO single-extent transport')

        class file_view:
            def __len__(self):
                return before.st_size

            def __getitem__(self, span):
                if not isinstance(span, slice) or span.step not in (None, 1):
                    raise TypeError('file view requires contiguous slices')
                start, end, _ = span.indices(before.st_size)
                size = max(0, end - start)
                if size > 1 << 20:
                    raise BundleError('validator read exceeds its bounded buffer')
                stream.seek(start)
                data = stream.read(size)
                if len(data) != size:
                    raise BundleError('container truncated during validation')
                return data

        result = parse(file_view(), **kwargs)
        after = os.fstat(stream.fileno())
        if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (
                after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise BundleError('container changed during validation')
        return result


def parse(blob: bytes, *, check_hashes=True, check_magic_bytes=True) -> dict:
    """Validate and return {'members': [{'type','name','data_off','data_len','sha256'}], ...}."""
    if len(blob) < HEADER_SIZE:
        raise BundleError('truncated header')
    magic, version, count, total, names_bytes, reserved0, r1, r2 = struct.unpack(
        '<8sIIQII16s16s', blob[:HEADER_SIZE])
    if magic != MAGIC:
        raise BundleError('bad magic')
    if version != VERSION:
        raise BundleError(f'unknown version {version}')
    if not (1 <= count <= MAX_MEMBERS):
        raise BundleError('member_count out of range')
    if total != len(blob):
        raise BundleError(f'total_bytes {total} != file size {len(blob)}')
    if total > MAX_TOTAL:
        raise BundleError('total exceeds ISO single-extent transport')
    if names_bytes > MAX_NAMES:
        raise BundleError('names_bytes exceeds limit')
    if reserved0 != 0 or r1 != b'\x00' * 16 or r2 != b'\x00' * 16:
        raise BundleError('reserved fields must be zero')

    entries_off = HEADER_SIZE
    entries_end = entries_off + ENTRY_SIZE * count
    if entries_end > len(blob):
        raise BundleError('entries truncated')
    names_off = entries_end
    names_end = names_off + names_bytes
    if names_end > len(blob):
        raise BundleError('names truncated')
    names_blob = blob[names_off:names_end]

    members = []
    types = []
    spans = []
    name_spans = []
    for i in range(count):
        entry_start = entries_off + i * ENTRY_SIZE
        typ, noff, nlen, reserved, doff, dlen = struct.unpack(
            '<IIIIQQ', blob[entry_start:entry_start + 32])
        digest = blob[entries_off + i * ENTRY_SIZE + 32:entries_off + i * ENTRY_SIZE + 64]
        if reserved != 0:
            raise BundleError(f'entry {i} reserved must be 0')
        if typ not in (TYPE_DASH, TYPE_XYPm, TYPE_DAILY, TYPE_AUX, TYPE_TOOL):
            raise BundleError(f'unknown type {typ}')
        if not (1 <= nlen <= MAX_NAME) or noff + nlen > names_bytes:
            raise BundleError(f'entry {i} name out of range')
        name = names_blob[noff:noff + nlen]
        try:
            name_s = name.decode('ascii')
        except UnicodeDecodeError as e:
            raise BundleError(f'entry {i} name not ascii') from e
        try:
            _check_name(name_s)
        except BundleError as e:
            raise BundleError(f'entry {i} {e}') from e
        if dlen < 1 or doff + dlen > total or doff < names_end:
            raise BundleError(f'entry {i} data range invalid')
        if doff % 4 != 0:
            raise BundleError(f'entry {i} data_off not 4-aligned')
        # gap before data region must be zero — checked loosely via first data_off
        if doff + dlen > total:
            raise BundleError(f'entry {i} past end')
        members.append({
            'type': typ, 'name': name_s, 'data_off': doff, 'data_len': dlen,
            'sha256': digest,
        })
        types.append(typ)
        spans.append((doff, doff + dlen))
        name_spans.append((noff, nlen))

    # The name region is a compact concatenation: intervals must exactly
    # partition [0, names_bytes), with no overlap or unused trailing bytes.
    cursor = 0
    for start, length in sorted(name_spans):
        if start != cursor:
            raise BundleError('name region is not compact')
        cursor += length
    if cursor != names_bytes:
        raise BundleError('name region has unused bytes')

    # Padding and every inter-member/trailing gap must be zero. Overlap alone
    # does not cover those bytes, which no member digest authenticates.
    def nonzero(start, end):
        return any(any(blob[offset:min(offset + (1 << 20), end)])
                   for offset in range(start, end, 1 << 20))

    spans_sorted = sorted(spans)
    cursor = names_end
    for start, end in spans_sorted:
        if start < cursor:
            raise BundleError('member data regions overlap')
        if nonzero(cursor, start):
            raise BundleError('non-zero alignment padding')
        cursor = end
    if nonzero(cursor, len(blob)):
        raise BundleError('non-zero trailing padding')

    if types.count(TYPE_DASH) != 1:
        raise BundleError('exactly one dash_elf required')
    if types.count(TYPE_XYPm) > 1 or types.count(TYPE_DAILY) > 1:
        raise BundleError('duplicate bootstrap/daily type')

    seen_names = set()
    for m in members:
        folded = m['name'].upper()
        if folded in seen_names:
            raise BundleError('duplicate member name (case-insensitive)')
        if m['type'] == TYPE_TOOL and folded == 'DASH':
            raise BundleError('type 5 name collides with type 1 target: dash')
        seen_names.add(folded)
        start, end = m['data_off'], m['data_off'] + m['data_len']
        if check_hashes:
            digest = hashlib.sha256()
            for offset in range(start, end, 1 << 20):
                digest.update(blob[offset:min(offset + (1 << 20), end)])
            if digest.digest() != m['sha256']:
                raise BundleError(f"sha256 mismatch: {m['name']}")
        if check_magic_bytes:
            if m['type'] in (TYPE_DASH, TYPE_TOOL):
                if blob[start:start + 4] != b'\x7fELF':
                    raise BundleError(f"type {m['type']} is not ELF: {m['name']}")
            else:
                # xpk v1: POSIX ustar magic at offset 257 of the first header
                if m['data_len'] < 263 or blob[start + 257:start + 263] != b'ustar\x00':
                    raise BundleError(f"xpk missing ustar magic: {m['name']}")

    return {
        'version': version,
        'total_bytes': total,
        'members': members,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build', help='assemble container from members')
    b.add_argument('-o', '--output', type=Path, required=True)
    b.add_argument('--manifest', type=Path, required=True,
                   help='JSON list: [{"type":1,"name":"dash","path":"..."}]')
    v = sub.add_parser('verify', help='validate an existing container')
    v.add_argument('container', type=Path)
    v.add_argument('--json', action='store_true')
    args = parser.parse_args()

    try:
        if args.cmd == 'build':
            spec = json.loads(args.manifest.read_text())
            members = []
            for item in spec:
                members.append((int(item['type']), item['name'], Path(item['path'])))
            info = build_files(members, args.output)
            print(json.dumps({
                'output': str(args.output), 'bytes': info['total_bytes'],
                'members': [{'type': m['type'], 'name': m['name'],
                             'data_len': m['data_len']} for m in info['members']],
            }, indent=2))
        else:
            info = parse_file(args.container)
            if args.json:
                print(json.dumps(info, default=lambda o: o.hex() if isinstance(o, bytes) else o,
                                 indent=2))
            else:
                print(f'OK version={info["version"]} bytes={info["total_bytes"]}')
                for m in info['members']:
                    print(f'  type={m["type"]} {m["name"]} len={m["data_len"]} sha={m["sha256"].hex()[:16]}…')
    except BundleError as e:
        print(f'REJECT: {e}', file=sys.stderr)
        return 1
    except (OSError, json.JSONDecodeError, KeyError, TypeError, ValueError) as e:
        print(f'REJECT: invalid manifest: {e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
