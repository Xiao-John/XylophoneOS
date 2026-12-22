#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify the real BIOS/EDD loader independently of optical boot."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
import make_boot_disk as disk


def fix_checksum(value):
    struct.pack_into('<I', value, 120, 0)
    struct.pack_into('<I', value, 120, (-sum(struct.unpack('<128I', value))) & 0xffffffff)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--payload', type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    if any(output.iterdir()):
        raise SystemExit('use a fresh disk-boot evidence directory')
    manifest = json.loads((system / 'manifest.json').read_text())
    checks = []
    report = {'version': 1, 'status': 'failed', 'scope': 'BIOS_EDD_kernel_transport',
              'system_manifest_sha256': disk.digest(system / 'manifest.json'),
              'system_build_id': manifest.get('build_id'),
              'kernel_sha256': disk.digest(system / manifest['boot_kernel']),
              'loader_sha256': disk.digest(system / 'kernel_loader_disk.bin'),
              'transport_overlay': manifest.get('boot_transport_overlay'),
              'checks': checks, 'not_run': ['real_cloud_instance', 'UEFI', 'SMP',
                                           'kernel_relocation', 'single_disk_files_partition']}
    guest = None

    def mark(name, **facts):
        checks.append(dict(name=name, passed=True, **facts))
        print('PASS ' + name, flush=True)

    try:
        payload = output / 'payload.elf'
        shutil.copyfile(args.payload, payload)
        with payload.open('r+b') as stream:
            stream.truncate((40 << 20) + 333)
            stream.seek(-257, 2)
            stream.write(bytes(range(256)) + b'!')
        image = output / 'system.img'
        receipt = disk.build(system, image, payload)
        report['image_receipt'] = receipt
        guest = Guest(image, 'disk_payload', disk_boot=True, iso=False, log_dir=output)
        guest.expect(b'xos64> ', timeout=90)
        assert '-cdrom' not in guest.command and not any('if=floppy' in value for value in guest.command)
        guest.expect(b'event=boot_info_valid memory_map=complete')
        match = re.search(rb'payload_bytes=(\d+) source=(0x[0-9a-fA-F]+)', guest.output)
        assert match and int(match[1]) == payload.stat().st_size
        address = int(match[2], 16)
        mark('no_optical_disk_boot_and_large_dynamic_payload', bytes=int(match[1]), physical=hex(address))
        guest.qmp('stop')
        snapshot = output / 'payload_ram.bin'
        guest.qmp('human-monitor-command', {'command-line': f'pmemsave {address:#x} {payload.stat().st_size} "{snapshot}"'})
        assert disk.digest(snapshot) == disk.digest(payload)
        layout = manifest['kernel_layout']
        pte_path = output / 'rodata_pte.bin'
        pte_address = layout['kernel_bootstrap_tables'] + (layout['kernel_rodata_start'] // 4096) * 8
        guest.qmp('human-monitor-command', {'command-line': f'pmemsave {pte_address:#x} 8 "{pte_path}"'})
        pte = struct.unpack('<Q', pte_path.read_bytes())[0]
        assert pte & 1 and not pte & 2 and pte & (1 << 63)
        mark('payload_exact_hash_and_kernel_readonly_nx', payload_sha256=disk.digest(snapshot), pte=hex(pte))
        guest.close()
        guest = None
        # Firmware discovers both Virtio identities through EDD. The current
        # kernel profile still chooses its own independent Files block backend.
        for backend in ('virtio', 'virtio-transitional'):
            guest = Guest(image, 'disk_' + backend, disk_boot=True, boot_disk_backend=backend,
                          iso=False, log_dir=output)
            guest.expect(b'xos64> ', timeout=90)
            guest.expect(b'event=boot_info_valid memory_map=complete')
            guest.close()
            guest = None
            mark('firmware_transport_' + backend)
        with image.open('rb') as stream:
            stream.seek(512)
            original_header = stream.read(512)
        malformed = output / 'malformed.img'
        cases = [
            ('unknown_version', 8, '<I', 3),
            ('source_outside_disk', 24, '<Q', receipt['image']['bytes']),
            ('overlapping_sources', 40, '<Q', receipt['kernel']['offset']),
            ('image_capacity', 16, '<Q', receipt['image']['bytes'] + 2048),
            ('layout_mismatch', 64, '<Q', 0x200000),
            ('reserved_field', 56, '<Q', 1),
            ('oversized_ram_module', 48, '<Q', 1 << 32),
        ]
        for name, offset, format_, value in cases:
            shutil.copyfile(image, malformed)
            changed = bytearray(original_header)
            struct.pack_into(format_, changed, offset, value)
            fix_checksum(changed)
            with malformed.open('r+b') as stream:
                stream.seek(512)
                stream.write(changed)
            guest = Guest(malformed, name, disk_boot=True, iso=False, log_dir=output)
            guest.expect(b'BOOT_ERROR: disk_header', timeout=30)
            assert b'event=kernel_enter' not in guest.output
            guest.close()
            guest = None
            mark('reject_' + name)
        shutil.copyfile(image, malformed)
        with malformed.open('r+b') as stream:
            stream.seek(receipt['kernel']['offset'] + 32)
            phoff = struct.unpack('<Q', stream.read(8))[0]
            stream.seek(receipt['kernel']['offset'] + phoff + 4)
            stream.write(struct.pack('<I', 7))
        guest = Guest(malformed, 'writable_code', disk_boot=True, iso=False, log_dir=output)
        guest.expect(b'BOOT_ERROR: iso_kernel_elf', timeout=30)
        assert b'event=kernel_enter' not in guest.output
        guest.close()
        guest = None
        mark('reject_writable_executable_segment')
        report['status'] = 'passed'
    finally:
        if guest is not None:
            guest.close()
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS BIOS/EDD transport: {len(checks)} checks')


if __name__ == '__main__':
    main()
