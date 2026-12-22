#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify single-disk streamed installation and the production u64 ELF reader."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from kernel_smoke import send_bytes
from xypm_image import Disk
import make_boot_disk as disk


def prefix_digest(path, count):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        while count:
            block = stream.read(min(count, 1 << 20))
            assert block
            value.update(block)
            count -= len(block)
    return value.hexdigest()


def sparse_kernel(system, output, manifest):
    """Create only disposable sparse extents, never hash/read a multi-TiB hole."""
    original = (system / manifest['boot_kernel']).read_bytes()
    shifted = bytearray(original)
    header = bytearray(original[:64])
    shift, source_offset = 1 << 32, 3 << 40
    phoff = struct.unpack_from('<Q', header, 32)[0]
    count = struct.unpack_from('<H', header, 56)[0]
    struct.pack_into('<Q', header, 32, shift + phoff)
    first_load = None
    for i in range(count):
        position = phoff + i * 56
        if struct.unpack_from('<I', shifted, position)[0] == 1:
            offset = struct.unpack_from('<Q', shifted, position + 8)[0]
            struct.pack_into('<Q', shifted, position + 8, offset + shift)
            if first_load is None:
                first_load = position
    assert first_load is not None
    length = shift + len(original)
    layout = re.sub(r'(?m)^%define kernel_elf_bytes \d+$',
                    '%define kernel_elf_bytes ' + str(length),
                    (system / 'kernel_layout.inc').read_text())
    profile = output / 'sparse_profile'
    profile.mkdir()
    (profile / 'kernel_layout.inc').write_text(layout)
    stage = profile / 'kernel_loader_disk.bin'
    subprocess.run(['nasm', '-f', 'bin', '-I', str(profile) + '/',
                    '-I', str(ROOT / 'src/boot/x86') + '/',
                    str(ROOT / 'src/boot/x86/kernel_loader_disk.asm'), '-o', str(stage)],
                   check=True, cwd=ROOT)
    assert stage.stat().st_size <= disk.LOADER_BYTES
    image = output / 'sparse_u64.img'
    total = disk.aligned(source_offset + length)
    source_header = disk.header(total, source_offset, length, 0, 0, manifest['kernel_layout'])
    with image.open('wb') as stream:
        stream.truncate(total)
        stream.write((system / 'boot_sector_disk.bin').read_bytes())
        stream.seek(512)
        stream.write(source_header)
        stream.seek(disk.LOADER_OFFSET)
        stream.write(stage.read_bytes())
        stream.seek(source_offset)
        stream.write(header)
        stream.seek(source_offset + shift)
        stream.write(shifted)
    facts = {'logical_image_bytes': total, 'source_offset': source_offset,
             'kernel_source_bytes': length, 'program_header_offset': shift + phoff,
             'original_kernel_sha256': hashlib.sha256(original).hexdigest(),
             'shifted_extent_sha256': hashlib.sha256(shifted).hexdigest(),
             'low_header_sha256': hashlib.sha256(header).hexdigest(),
             'loader_sha256': disk.digest(stage), 'source_header_sha256': hashlib.sha256(source_header).hexdigest(),
             'unwritten_extents': 'zero-filled sparse holes; no complete image digest claimed'}
    return image, facts, source_offset + shift + first_load + 8


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--backend', choices=('ata', 'virtio', 'virtio-transitional'), default='ata',
                        help='single-disk firmware and manifest-sealed Files backend')
    parser.add_argument('--negative-only', action='store_true',
                        help='independently rerun corruption and sparse-source checks')
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise SystemExit('use a fresh streamed-boot evidence directory')
    manifest = json.loads((system / 'manifest.json').read_text())
    storage = manifest.get('storage_backend', {})
    expected = 'ata_primary_master' if args.backend == 'ata' else 'virtio_blk_modern'
    if storage.get('backend') != expected or (args.backend != 'ata' and storage.get('pci_instance') != 49):
        raise ValueError('system manifest does not match the selected single-disk Files profile')
    checks = []
    report = {'version': 1, 'status': 'failed', 'scope': 'single_BIOS_disk_Files_and_u64_kernel_sources',
              'system_manifest_sha256': disk.digest(system / 'manifest.json'),
              'system_build_id': manifest['build_id'], 'backend': args.backend, 'storage_backend': storage,
              'negative_only': args.negative_only, 'checks': checks,
              'not_run': ['real_cloud_instance', 'UEFI', 'kernel_relocation', 'private_Pumpkin_storage',
                          'FAT32_files_above_4GiB']}
    if args.backend == 'ata':
        report['not_run'].append('Virtio_Files_profile')
    guest = None

    def mark(name, **facts):
        checks.append(dict(name=name, passed=True, **facts))
        print('PASS ' + name, flush=True)

    try:
        payload = output / 'payload.elf'
        shutil.copyfile(system / 'user_hello.elf', payload)
        with payload.open('r+b') as stream:
            stream.truncate((40 << 20) + 333)
            stream.seek(-257, 2)
            stream.write(bytes(range(256)) + b'!')
        image = output / 'system.img'
        receipt = disk.build(system, image, payload, data_mib=512, stream_payload=True)
        report['image_receipt'] = receipt
        prefix_bytes = receipt['data_partition']['offset']
        prefix_before = prefix_digest(image, prefix_bytes)
        for cold in (() if args.negative_only else (False, True)):
            guest = Guest(image, 'cold' if cold else 'install', disk_boot=True,
                          boot_disk_backend=args.backend, log_dir=output)
            guest.expect(b'xos64> ', timeout=90)
            assert '-cdrom' not in guest.command and not any('if=floppy' in value for value in guest.command)
            match = re.search(rb'payload_bytes=(\d+) source=(0x[0-9a-fA-F]+)', guest.output)
            assert match and int(match[1]) == 128
            if not cold:
                guest.qmp('stop')
                reference_ram = output / 'reference_ram.bin'
                address = int(match[2], 16)
                guest.qmp('human-monitor-command', {'command-line': f'pmemsave {address:#x} 128 "{reference_ram}"'})
                with image.open('rb') as stream:
                    stream.seek(512 + 128)
                    assert reference_ram.read_bytes() == stream.read(128)
                guest.qmp('cont')
                mark('no_optical_and_only_128_byte_boot_reference', payload_bytes=payload.stat().st_size,
                     boot_module_bytes=128, physical=hex(address))
            start = len(guest.output)
            send_bytes(guest, b'run\r')
            accepted = b'[files] boot payload source=file bytes=41943373'
            outcome = guest.expect_any((accepted, b'[files] boot payload source rejected', b'[panic]'),
                                       start=start, timeout=900)
            assert outcome == accepted, f'file source admission failed: {outcome!r}'
            print('Progress: complete source hash verified (' + ('cold' if cold else 'initial') + ')', flush=True)
            if not cold:
                guest.expect(b'[files] dash installed bytes=41943373', start=start, timeout=900)
            guest.expect_supervisor(start=start, timeout=120)
            start = len(guest.output)
            send_bytes(guest, b'/usr/bin/dash\r')
            guest.expect(b'hello from file', start=start, timeout=90)
            guest.expect_supervisor(start=start, timeout=30)
            start = len(guest.output)
            send_bytes(guest, b'sync\r')
            guest.expect(b'[files] sync=ok', start=start, timeout=60)
            guest.close()
            guest = None
            with Disk(image, output, read_only=True) as filesystem:
                installed = filesystem.export('/usr/bin/dash')
                assert disk.digest(installed) == disk.digest(payload)
            assert prefix_digest(image, prefix_bytes) == prefix_before
            mark('cold_boot_persisted_execution' if cold else 'streamed_install_exact_hash_and_execution',
                 installed_sha256=disk.digest(installed), boot_prefix_sha256=prefix_before)
        # Use a fresh disk and alter only the file after its reference was sealed.
        malformed = output / 'mismatched.img'
        disk.build(system, malformed, payload, data_mib=512, stream_payload=True)
        changed = output / 'changed.elf'
        shutil.copyfile(payload, changed)
        with changed.open('r+b') as stream:
            stream.seek(-1, 2)
            stream.write(b'?')
        with Disk(malformed, output) as filesystem:
            # The host tool deliberately uses CREATE_NEW; replace only this
            # disposable fixture's source while preserving its sealed header.
            filesystem.command('remove', disk.REFERENCE_PATH)
            filesystem.command('import', disk.REFERENCE_PATH, changed)
            filesystem.command('sync')
        guest = Guest(malformed, 'hash_mismatch', disk_boot=True,
                      boot_disk_backend=args.backend, log_dir=output)
        guest.expect(b'xos64> ', timeout=90)
        send_bytes(guest, b'run\r')
        guest.expect(b'[files] boot payload source rejected', timeout=900)
        guest.expect_supervisor(timeout=90)
        guest.close()
        guest = None
        with Disk(malformed, output, read_only=True) as filesystem:
            assert filesystem.info('/usr/bin/dash') is None
        mark('hash_mismatch_rejected_before_any_install_write')
        sparse, facts, segment_offset_field = sparse_kernel(system, output, manifest)
        report['sparse_fixture'] = facts
        guest = Guest(sparse, 'u64_sources', disk_boot=True,
                      boot_disk_backend=args.backend, log_dir=output)
        guest.expect(b'xos64> ', timeout=120)
        guest.expect(b'event=boot_info_valid memory_map=complete')
        guest.close()
        guest = None
        mark('real_ELF_headers_and_segments_above_4GiB_from_disk_above_2TiB', **facts)
        with sparse.open('r+b') as stream:
            stream.seek(segment_offset_field)
            stream.write(struct.pack('<Q', facts['kernel_source_bytes'] - 1))
        guest = Guest(sparse, 'u64_out_of_bounds', disk_boot=True,
                      boot_disk_backend=args.backend, log_dir=output)
        guest.expect(b'BOOT_ERROR: iso_kernel_elf', timeout=60)
        assert b'event=kernel_enter' not in guest.output
        guest.close()
        guest = None
        mark('u64_segment_out_of_bounds_rejected_before_kernel_entry')
        sparse.unlink()
        report['status'] = 'passed'
    finally:
        if guest is not None:
            guest.close()
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS streamed single-disk boot: {len(checks)} checks', flush=True)


if __name__ == '__main__':
    main()
