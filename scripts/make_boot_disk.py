#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build a versioned BIOS/EDD boot disk from one manifest-bound XOS system."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import tempfile

MAGIC = b'XOSBOOT1'
BLOCK = 2048
LOADER_OFFSET = 2048
LOADER_BYTES = 16384
HEADER_OFFSET = 512
HEADER_BYTES = 512
PROFILE_FILE_LIMIT = 0xfffffffffffff800
RAM_PAYLOAD_LIMIT = 0xfffff800
FILES_PAYLOAD_LIMIT = 0xfffffffe  # xos::file::fat32_max_file_bytes
REFERENCE_PATH = '/boot/xos-install.payload'
LAYOUT = ('kernel_load_address', 'kernel_memory_end', 'kernel_rodata_start',
          'kernel_data_start', 'kernel_bootstrap_tables')


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            value.update(block)
    return value.hexdigest()


def aligned(value, alignment=BLOCK):
    if not 0 <= value <= (1 << 64) - alignment:
        raise ValueError('boot extent cannot be represented as an aligned u64')
    return (value + alignment - 1) & -alignment


def header(image_bytes, kernel_offset, kernel_bytes, payload_offset, payload_bytes, layout, reference=None):
    values = (image_bytes, kernel_offset, kernel_bytes, payload_offset, payload_bytes)
    if any(type(value) is not int or not 0 <= value < 1 << 64 for value in values):
        raise ValueError('disk dimensions must be unsigned 64-bit integers')
    if image_bytes % BLOCK or kernel_offset % BLOCK or kernel_offset < LOADER_OFFSET + LOADER_BYTES:
        raise ValueError('unaligned image or kernel source overlapping boot stages')
    if not 0 < kernel_bytes <= PROFILE_FILE_LIMIT:
        raise ValueError('kernel exceeds the BIOS compatibility file profile')
    if aligned(kernel_bytes) > image_bytes - kernel_offset:
        raise ValueError('kernel source exceeds the image')
    if reference is not None:
        if len(reference) != 128 or payload_offset != 0 or payload_bytes != 128:
            raise ValueError('invalid file-source reference')
    elif payload_bytes:
        if payload_bytes > RAM_PAYLOAD_LIMIT or payload_offset % BLOCK or (
                payload_offset < kernel_offset + aligned(kernel_bytes)) or (
                aligned(payload_bytes) > image_bytes - payload_offset):
            raise ValueError('invalid/overlapping payload source extent')
    elif payload_offset:
        raise ValueError('absent payload requires a zero offset')
    if any(type(layout.get(name)) is not int or not 0 <= layout[name] < 1 << 32 for name in LAYOUT):
        raise ValueError('unsupported kernel layout')
    start, end, rodata, data, tables = (layout[name] for name in LAYOUT)
    if not (0x100000 == start < rodata <= data <= tables < end < 0x40000000):
        raise ValueError('kernel layout violates the fixed ET_EXEC compatibility profile')
    if any(value % 4096 for value in (start, end, rodata, data, tables)):
        raise ValueError('kernel layout must be page aligned')
    result = bytearray(HEADER_BYTES)
    struct.pack_into('<8sII5Q', result, 0, MAGIC, 2 if reference else 1, HEADER_BYTES, *values)
    if reference:
        struct.pack_into('<Q', result, 56, 1)
        result[128:256] = reference
    struct.pack_into('<5Q', result, 64, *(layout[name] for name in LAYOUT))
    struct.pack_into('<I', result, 120, (-sum(struct.unpack('<128I', result))) & 0xffffffff)
    return bytes(result)


def checked_source(system, manifest, name):
    if not isinstance(name, str) or Path(name).is_absolute() or '..' in Path(name).parts:
        raise ValueError('unsafe artifact name')
    source = system / name
    record = manifest.get('artifacts', {}).get(name, {})
    if source.stat().st_size != record.get('bytes') or digest(source) != record.get('sha256'):
        raise ValueError('artifact differs from system manifest: ' + name)
    return source


def copy_source(output, source, expected_bytes, expected_digest):
    value = hashlib.sha256()
    with source.open('rb') as stream:
        before = os.fstat(stream.fileno())
        if before.st_size != expected_bytes:
            raise ValueError('boot input changed before copying')
        remaining = expected_bytes
        while remaining:
            data = stream.read(min(remaining, 1 << 20))
            if not data:
                raise ValueError('boot input truncated while copying')
            output.write(data)
            value.update(data)
            remaining -= len(data)
        after = os.fstat(stream.fileno())
        if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (
                after.st_size, after.st_mtime_ns, after.st_ctime_ns) or value.hexdigest() != expected_digest:
            raise ValueError('boot input changed while copying')



def write_data_partition(output, parent, offset, size_mib, payload, payload_bytes, payload_hash):
    # FatFs already discovers a first MBR FAT partition; the block backend
    # remains raw whole-device LBA and never applies a second partition offset.
    from make_work_disk import create_fat32
    from xypm_image import Disk
    with tempfile.TemporaryDirectory(prefix='.xos_partition_', dir=parent) as temporary:
        work = Path(temporary)
        volume = work / 'fat32.img'
        create_fat32(volume, size_mib)
        if payload:
            snapshot = work / 'payload.snapshot'
            with snapshot.open('wb') as target:
                copy_source(target, payload, payload_bytes, payload_hash)
            with Disk(volume, work) as filesystem:
                filesystem.command('mkdir', '/boot')
                filesystem.command('import', REFERENCE_PATH, snapshot)
                filesystem.command('sync')
                exported = filesystem.export(REFERENCE_PATH)
                if digest(exported) != payload_hash:
                    raise ValueError('stored installation source differs from its boot reference')
        with volume.open('r+b') as target:
            for sector in (0, 6):
                target.seek(sector * 512 + 28)
                target.write(struct.pack('<I', offset // 512))
        # All-zero blocks remain sparse in the newly truncated output. This is
        # an image formatter, never an in-place operation on a user's disk.
        output.seek(offset)
        with volume.open('rb') as source:
            remaining = size_mib << 20
            while remaining:
                block = source.read(min(remaining, 1 << 20))
                if not block:
                    raise ValueError('formatted data partition truncated')
                if any(block):
                    output.write(block)
                else:
                    output.seek(len(block), os.SEEK_CUR)
                remaining -= len(block)


def build(system, output, payload=None, kernel_offset=1 << 20, data_mib=0, stream_payload=False):
    system, output = system.resolve(), output.resolve()
    manifest_path = system / 'manifest.json'
    manifest_bytes = manifest_path.read_bytes()
    manifest_hash = hashlib.sha256(manifest_bytes).hexdigest()
    manifest = json.loads(manifest_bytes)
    if manifest.get('disk_boot_profile') != 'bios_edd_xosboot1':
        raise ValueError('system manifest lacks the BIOS/EDD disk profile')
    kernel_name = manifest.get('boot_kernel')
    kernel = checked_source(system, manifest, kernel_name)
    boot = checked_source(system, manifest, 'boot_sector_disk.bin')
    loader = checked_source(system, manifest, 'kernel_loader_disk.bin')
    if boot.stat().st_size != 512 or boot.read_bytes()[-2:] != b'\x55\xaa':
        raise ValueError('invalid disk boot sector')
    if not 6 <= loader.stat().st_size <= LOADER_BYTES:
        raise ValueError('disk loader exceeds its bounded stage slot')
    payload = payload.resolve() if payload else None
    kernel_bytes = manifest['artifacts'][kernel_name]['bytes']
    payload_bytes = payload.stat().st_size if payload else 0
    if payload and not payload_bytes:
        raise ValueError('empty supplied payload')
    if data_mib and not 512 <= data_mib <= 2048:
        raise ValueError('data partition profile supports 512..2048 MiB')
    if stream_payload and (not payload or not data_mib):
        raise ValueError('streamed payload requires a source and a FAT32 data partition')
    if payload_bytes > FILES_PAYLOAD_LIMIT:
        raise ValueError('installation source exceeds the native Files/FAT32 file limit')
    payload_offset = kernel_offset + aligned(kernel_bytes) if payload and not stream_payload else 0
    boot_end = (payload_offset + payload_bytes) if payload_offset else (kernel_offset + kernel_bytes)
    data_offset = aligned(boot_end, 1 << 20) if data_mib else 0
    image_bytes = data_offset + (data_mib << 20) if data_mib else aligned(boot_end, 1 << 20)
    if data_mib and (data_offset // 512 > 0xffffffff or image_bytes // 512 > 0xffffffff):
        raise ValueError('MBR/FAT32 partition cannot represent the source geometry')
    reference = None
    payload_hash = digest(payload) if payload else None
    if stream_payload:
        reference = bytearray(128)
        struct.pack_into('<8sIIQII', reference, 0, b'XOSBREF1', 1, 128,
                         payload_bytes, len(REFERENCE_PATH), 0)
        reference[32:64] = bytes.fromhex(payload_hash)
        reference[64:64 + len(REFERENCE_PATH)] = REFERENCE_PATH.encode('ascii')
    source_header = header(image_bytes, kernel_offset, kernel_bytes, payload_offset,
                           128 if reference else payload_bytes, manifest['kernel_layout'], reference)
    sources = [(0, boot), (LOADER_OFFSET, loader), (kernel_offset, kernel)]
    # Carry original manifest identities through every copy. Recapturing a
    # source digest after admission would accept a file changed in between.
    inputs = []
    for offset, source in sources:
        record = manifest['artifacts'][source.relative_to(system).as_posix()]
        inputs.append((offset, source, record['bytes'], record['sha256']))
    if payload and not stream_payload:
        sources.append((payload_offset, payload))
        inputs.append((payload_offset, payload, payload_bytes, payload_hash))
    if output in {source for _, source in sources} or output == payload or (output.exists() and not output.is_file()):
        raise ValueError('output must be an ordinary image separate from every input')
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=output.parent, prefix=output.name + '.',
                                         suffix='.tmp', delete=False) as stream:
            temporary = Path(stream.name)
            stream.truncate(image_bytes)
            for offset, source, size, sha in inputs:
                stream.seek(offset)
                copy_source(stream, source, size, sha)
            stream.seek(HEADER_OFFSET)
            stream.write(source_header)
            if data_mib:
                write_data_partition(stream, output.parent, data_offset, data_mib,
                                     payload if stream_payload else None, payload_bytes, payload_hash)
                partition = struct.pack('<B3sB3sII', 0x80, b'\xfe\xff\xff', 0x0c,
                                        b'\xfe\xff\xff', data_offset // 512, (data_mib << 20) // 512)
                stream.seek(446)
                stream.write(partition + bytes(48))
            stream.flush()
            os.fsync(stream.fileno())
        image_hash = digest(temporary)
        if digest(manifest_path) != manifest_hash:
            raise ValueError('system manifest changed before disk image publication')
        temporary.replace(output)
        temporary = None
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    receipt = {'version': 1, 'status': 'built_unverified', 'profile': 'bios_edd_xosboot1',
               'system_build_id': manifest.get('build_id'),
               'system_manifest_sha256': manifest_hash,
               'image': {'bytes': image_bytes, 'sha256': image_hash},
               'kernel': {'offset': kernel_offset, 'bytes': kernel_bytes,
                          'sha256': manifest['artifacts'][kernel_name]['sha256']},
               'payload': {'offset': payload_offset, 'bytes': payload_bytes,
                           'sha256': payload_hash, 'file_backed': stream_payload,
                           'path': REFERENCE_PATH if stream_payload else None},
               'data_partition': {'offset': data_offset, 'bytes': data_mib << 20} if data_mib else None,
               'header_sha256': hashlib.sha256(source_header).hexdigest(),
               'not_run': ['guest_boot', 'files_persistence', 'cloud_instance', 'uefi']}
    output.with_suffix(output.suffix + '.json').write_text(json.dumps(receipt, indent=2) + '\n')
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--payload', type=Path)
    parser.add_argument('--data-mib', type=int, default=0)
    parser.add_argument('--stream-payload', action='store_true')
    parser.add_argument('--kernel-offset', type=lambda text: int(text, 0), default=1 << 20)
    args = parser.parse_args()
    try:
        result = build(args.system, args.output, args.payload, args.kernel_offset, args.data_mib, args.stream_payload)
    except (OSError, ValueError, KeyError) as error:
        raise SystemExit('disk image: ' + str(error)) from error
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
