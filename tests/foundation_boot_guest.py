#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Boot real segmented ELF, dynamic RAM payload, streamed install and large module."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
import boot_smoke
from boot_smoke import Guest
from make_work_disk import create_fat32
from task_smoke import send_bytes
from xypm_image import Disk
from foundation_memory_guest import command_recipe, verify_system


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def write_evidence(output, report, bindings):
    (output / 'report.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')
    manifest = output / 'manifest.json'
    temporary = output / 'manifest.json.tmp'
    files = {path.relative_to(output).as_posix(): sha(path)
             for path in sorted(output.rglob('*'))
             if path.is_file() and path not in (manifest, temporary)}
    temporary.write_text(json.dumps({'version': 1, 'files': files,
                                    'external_bindings': bindings}, indent=2, sort_keys=True) + '\n')
    temporary.replace(manifest)


def iso_records(path):
    with path.open('rb') as stream:
        stream.seek(16 * 2048 + 158)
        root = struct.unpack('<I', stream.read(4))[0] * 2048
        stream.seek(root)
        data = stream.read(2048)
    cursor, result = 0, {}
    while cursor < len(data) and data[cursor]:
        length, name_size = data[cursor], data[cursor + 32]
        name = data[cursor + 33:cursor + 33 + name_size]
        result[name] = {'record': root + cursor, 'lba': struct.unpack_from('<I', data, cursor + 2)[0]}
        cursor += length
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--payload-elf', type=Path)
    parser.add_argument('--require-new-capacity', action='store_true')
    args = parser.parse_args()
    build, output = args.system.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    assert not any(output.iterdir()), 'use a fresh evidence directory'
    checks = []
    report = {'version': 1, 'status': 'failed', 'checks': checks,
              'scope': {'firmware': 'BIOS', 'machine': 'pc-i440fx-10.0', 'accel': 'TCG', 'ram_mib': 512},
              'not_run': ['UEFI', 'real hardware', 'kernel relocation', 'optical streaming without RAM module']}
    bindings = {}
    guest = None

    def mark(name, **details):
        checks.append({'name': name, 'passed': True, **details})
        print('PASS ' + name, flush=True)

    try:
        binding = verify_system(build)
        bindings['system'] = binding
        system = json.loads((build / 'manifest.json').read_text())
        kernel = build / system['boot_kernel']
        assert system['capacity_probe'] and system['boot_kernel_iso_name'] == 'KERNEL.ELF'
        assert sha(kernel) == system['artifacts'][kernel.name]['sha256']
        symbols = {}
        for line in subprocess.check_output(['x86_64-elf-nm', '-n', str(build / 'kernel.elf')], text=True).splitlines():
            fields = line.split()
            if len(fields) == 3:
                symbols[fields[2]] = int(fields[0], 16)
        if args.require_new_capacity:
            assert kernel.stat().st_size > 8 * 1024 * 1024
            assert symbols['kernel_end'] - symbols['kernel_start'] > 16 * 1024 * 1024
        payload = output / 'large_payload.elf'
        original_payload = args.payload_elf or build / 'user_hello.elf'
        bindings['payload_source'] = {'name': original_payload.name, 'sha256': sha(original_payload)}
        bindings['kernel'] = {'name': kernel.name, 'sha256': sha(kernel)}
        shutil.copyfile(original_payload, payload)
        payload_size = 40 * 1024 * 1024 + 333
        assert payload.stat().st_size < payload_size
        with payload.open('r+b') as stream:
            stream.truncate(payload_size)
            stream.seek(-257, 2)
            stream.write(bytes(range(256)) + b'!')
        iso = output / 'large.iso'
        # The builder locates the project by walking up from its input manifest.
        # Keep protocol inputs/outputs below the project, outside report leaves.
        input_root = ROOT / 'build'
        input_root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='xos_boot_inputs_', dir=input_root) as temporary:
            work = Path(temporary)
            payload_manifest = work / 'payload_manifest.json'
            payload_manifest.write_text(json.dumps({'elf': str(payload), 'sha256': sha(payload)}))
            with (output / 'install_build.log').open('w') as log:
                subprocess.run([sys.executable, str(ROOT / 'scripts/build_install_iso.py'), '--build-dir', str(build),
                                '--dash-manifest', str(payload_manifest), '--output', str(iso),
                                '--manifest', str(work / 'install_manifest.json')], check=True,
                               stdout=log, stderr=subprocess.STDOUT)
        report.update(build_id=system['build_id'], source_and_artifact_binding_before='passed',
                      git_commit=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
                      iso_file=iso.name, kernel_file=kernel.name, kernel_bytes=kernel.stat().st_size,
                      kernel_memory_bytes=symbols['kernel_end'] - symbols['kernel_start'],
                      payload_file=payload.name, payload_bytes=payload_size)
        disk = output / 'work.img'
        assert not disk.exists(), 'use a fresh output directory for a clean installation'
        create_fat32(disk, 512)
        guest = Guest(iso, 'large', iso=True, work_disk=disk, log_dir=output)
        executable = Path(guest.command[0]).resolve()
        bindings['qemu'] = {'executable_sha256': sha(executable)}
        report['qemu'] = subprocess.check_output([str(executable), '--version'], text=True, timeout=10).splitlines()[0]
        report['qemu_command_recipe'] = [part.replace(str(output), '${OUTPUT}') for part in
                                        command_recipe(guest.command, build, disk, guest)]
        guest.expect(b'xos64> ', timeout=75)
        expected_probe = system['capacity_probe_mib'] * 1024 * 1024
        guest.expect(f'capacity_probe_verified bytes={expected_probe}'.encode())
        payload_source = re.search(rb'payload_bytes=(\d+) source=(0x[0-9a-fA-F]+)', guest.output)
        assert payload_source and int(payload_source[1]) == payload_size
        address = int(payload_source[2], 16)
        assert address == (symbols['kernel_end'] + 4095) & ~4095
        mark('segmented_kernel_exact_probe_and_dynamic_module', payload_physical=hex(address))
        guest.qmp('stop')
        pte_path = output / 'rodata_pte.bin'
        page = symbols['capacity_probe_end'] - 4096
        pte_address = symbols['kernel_bootstrap_tables'] + (page // 4096) * 8
        guest.qmp('human-monitor-command', {'command-line': f'pmemsave {pte_address:#x} 8 "{pte_path}"'})
        pte = struct.unpack('<Q', pte_path.read_bytes())[0]
        assert pte & 1 and not pte & 2 and pte & (1 << 63)
        ram = output / 'payload_ram.bin'
        guest.qmp('human-monitor-command', {'command-line': f'pmemsave {address:#x} {payload_size} "{ram}"'})
        assert sha(ram) == sha(payload)
        guest.qmp('cont')
        mark('actual_rodata_readonly_nx_and_full_payload_hash', pte=hex(pte))
        start = len(guest.output)
        send_bytes(guest, b'run\r')
        guest.expect(b'[files] dash installed bytes=', start=start, timeout=900)
        guest.expect_supervisor(start=start, timeout=60)
        start = len(guest.output)
        send_bytes(guest, b'exec hello\r')
        guest.expect(b'FOUNDATION_BOOT_MODULE_OK bytes=196608 bss=8192', start=start, timeout=60)
        guest.expect_supervisor(start=start, timeout=60)
        mark('real_boot_module_over_128k_and_zero_fill')
        if args.payload_elf is None:
            start = len(guest.output)
            send_bytes(guest, b'/usr/bin/dash\r')
            guest.expect(b'FOUNDATION_BOOT_MODULE_OK bytes=196608 bss=8192', start=start, timeout=90)
            guest.expect_supervisor(start=start, timeout=60)
            mark('installed_large_file_uses_common_elf_reader')
        start = len(guest.output)
        send_bytes(guest, b'sync\r')
        guest.expect(b'[files] sync=ok', start=start, timeout=45)
        guest.qmp('stop')
        guest.qmp('human-monitor-command', {'command-line': f'pmemsave {address:#x} {payload_size} "{ram}"'})
        assert sha(ram) == sha(payload)
        guest.qmp('cont')
        guest.close()
        guest = None
        with Disk(disk, output, True) as volume:
            installed = volume.export('/usr/bin/dash')
            assert sha(installed) == sha(payload)
        mark('payload_above_32m_streamed_to_fat_exact_hash_and_reserved_across_allocations')
        records = iso_records(iso)
        kernel_base = records[b'KERNEL.ELF;1']['lba'] * 2048
        with kernel.open('rb') as stream:
            header = stream.read(64)
        phoff = struct.unpack_from('<Q', header, 32)[0]
        cases = [
            ('kernel_size', records[b'KERNEL.ELF;1']['record'] + 10,
             struct.pack('<I', 9 << 20) + struct.pack('>I', 9 << 20), b'iso_kernel_size'),
            ('payload_size', records[b'DASH.ELF;1']['record'] + 10,
             struct.pack('<I', 0xffffffff) + struct.pack('>I', 0xffffffff), b'iso_payload_size'),
            ('extent', records[b'DASH.ELF;1']['record'] + 2,
             struct.pack('<I', iso.stat().st_size // 2048 + 1) +
             struct.pack('>I', iso.stat().st_size // 2048 + 1), b'iso_extent'),
            ('writable_code', kernel_base + phoff + 4, struct.pack('<I', 7), b'iso_kernel_elf'),
            ('elf_filesz_overflow', kernel_base + phoff + 32, struct.pack('<Q', ~0 & ((1 << 64) - 1)),
             b'iso_kernel_elf'),
            ('elf_phdr_overflow', kernel_base + 32, struct.pack('<Q', 0xfffffff0), b'iso_kernel_elf'),
            ('directory_record', records[b'KERNEL.ELF;1']['record'], b'\x03', b'iso_directory'),
        ]
        malformed = output / 'malformed.iso'
        for name, offset, data, error in cases:
            shutil.copyfile(iso, malformed)
            with malformed.open('r+b') as stream:
                stream.seek(offset)
                stream.write(data)
            guest = Guest(malformed, name, iso=True, log_dir=output)
            guest.expect(b'BOOT_ERROR: ' + error, timeout=75)
            assert b'event=kernel_enter' not in guest.output
            guest.close()
            guest = None
            mark('reject_' + name)
        command = boot_smoke.qemu_command
        low_ram_mib = (symbols['kernel_end'] + (8 << 20) + (1 << 20) - 1) >> 20

        def low_ram(*positional, **keywords):
            value = command(*positional, **keywords)
            value[value.index('-m') + 1] = f'{low_ram_mib}M'
            return value

        with mock.patch('boot_smoke.qemu_command', low_ram):
            guest = Guest(iso, 'insufficient_ram', iso=True, log_dir=output)
        guest.expect(b'BOOT_ERROR: iso_payload_memory', timeout=75)
        assert b'event=kernel_enter' not in guest.output
        guest.close()
        guest = None
        mark('reject_module_without_a_fitting_usable_ram_interval', ram_mib=low_ram_mib)
        # The linked probe checks actual section contents after segmented loading.
        # Find its ELF file offset instead of assuming an ET_EXEC flat binary.
        probe_tail = symbols['capacity_probe_end'] - 1
        with kernel.open('rb') as stream:
            stream.seek(phoff)
            headers = stream.read(struct.unpack_from('<H', header, 56)[0] * 56)
            offsets = [offset + probe_tail - address
                       for kind, flags, offset, address, physical, size, memory, alignment
                       in struct.iter_unpack('<II6Q', headers)
                       if kind == 1 and address <= probe_tail < address + size]
            assert len(offsets) == 1
            stream.seek(offsets[0])
            corrupted = bytes([stream.read(1)[0] ^ 1])
        shutil.copyfile(iso, malformed)
        with malformed.open('r+b') as stream:
            stream.seek(kernel_base + offsets[0])
            stream.write(corrupted)
        guest = Guest(malformed, 'corrupt_probe', iso=True, log_dir=output)
        guest.expect(b'reason=capacity_probe_corrupt', timeout=75)
        guest.close()
        guest = None
        mark('reject_corrupted_linked_probe_tail')
        optical_bps = 2 * 1024 * 1024

        def slow_optical(*positional, **keywords):
            value = command(*positional, **keywords)
            index = value.index('-cdrom')
            filename = value[index + 1].replace(',', ',,')
            value[index:index + 2] = ['-drive',
                f'file={filename},if=ide,index=2,media=cdrom,format=raw,bps_rd={optical_bps}']
            return value

        with mock.patch('boot_smoke.qemu_command', slow_optical):
            guest = Guest(iso, 'slow_optical', iso=True, qmp_enabled=False, log_dir=output)
        guest.expect(b'xos64> ', timeout=150)
        guest.expect(f'capacity_probe_verified bytes={expected_probe}'.encode())
        guest.expect(f'payload_bytes={payload_size}'.encode())
        guest.close()
        guest = None
        mark('delayed_optical_segment_and_payload_reads_complete', bytes_per_second=optical_bps)
        assert verify_system(build) == binding, 'source or system changed during acceptance'
        report['source_and_artifact_binding_after'] = 'passed'
        report['status'] = 'passed'
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            if guest is not None:
                guest.close()
        except Exception as error:
            report['status'] = 'failed'
            report['close_error'] = str(error)
            raise
        finally:
            write_evidence(output, report, bindings)
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == '__main__':
    main()
