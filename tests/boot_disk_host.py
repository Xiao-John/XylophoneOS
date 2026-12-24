#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check boot-container admission and atomic, bounded image publication."""
import errno
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import sys
import tempfile
import tracemalloc
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import make_boot_disk as disk
import make_work_disk as work

LAYOUT = {'kernel_load_address': 0x100000, 'kernel_memory_end': 0x800000,
          'kernel_rodata_start': 0x200000, 'kernel_data_start': 0x400000,
          'kernel_bootstrap_tables': 0x7f0000}


class boot_disk_tests(unittest.TestCase):
    def test_sparse_partition_copy(self):
        # Guard both neighbors and compare all bytes, including a partial tail.
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / 'formatted.img'
            with source.open('wb') as stream:
                stream.seek(512)
                stream.write(b'first')
                stream.seek(2 << 20)
                stream.write(b'last')
                stream.truncate((2 << 20) + 19)
            size = source.stat().st_size
            expected = b'left' + source.read_bytes() + b'right'
            queries = {'native': None,
                       'unsupported': [OSError(errno.EINVAL, 'unsupported')],
                       'partial': [512, 517, OSError(errno.EOPNOTSUPP, 'unsupported')],
                       'trailing_hole': [512, 517, 2 << 20, (2 << 20) + 4, OSError(errno.ENXIO, 'end')],
                       'no_hole': [0, OSError(errno.ENXIO, 'no hole')]}
            for mode, results in queries.items():
                with self.subTest(mode=mode), tempfile.TemporaryFile() as output:
                    output.write(b'left')
                    output.seek(4 + size)
                    output.write(b'right')
                    if results is None:
                        work.copy_sparse(source, output, 4, size)
                    else:
                        with mock.patch.multiple(work.os, SEEK_DATA=3, SEEK_HOLE=4, create=True), \
                                mock.patch.object(work.os, 'lseek', side_effect=results) as seek:
                            work.copy_sparse(source, output, 4, size)
                            self.assertEqual(seek.call_count, len(results))
                    output.seek(0)
                    self.assertEqual(output.read(), expected)
            with tempfile.TemporaryFile() as output, self.assertRaises(ValueError):
                work.copy_sparse(source, output, 0, size + 1)

    def test_header_and_64_bit_source_offsets(self):
        offset = 3 << 40
        value = disk.header(offset + 0x400000, offset, 0x200000, offset + 0x200000,
                            0x100000, LAYOUT)
        self.assertEqual(value[:8], b'XOSBOOT1')
        self.assertEqual(struct.unpack_from('<Q', value, 24)[0], offset)
        self.assertEqual(sum(struct.unpack('<128I', value)) & 0xffffffff, 0)
        self.assertEqual(value[56:64] + value[104:120] + value[124:], bytes(412))

    def test_full_width_kernel_source_length(self):
        offset, length = 3 << 40, (5 << 30) + 7
        value = disk.header(disk.aligned(offset + length), offset, length, 0, 0, LAYOUT)
        self.assertEqual(struct.unpack_from('<Q', value, 32)[0], length)
        with self.assertRaises(ValueError):
            disk.header(disk.aligned(offset + length) - 2048, offset, length, 0, 0, LAYOUT)
        with self.assertRaises(ValueError):
            disk.header(0xfffffffffffff800, offset, 0xfffffffffffff800, 0, 0, LAYOUT)

    def test_range_and_layout_rejections(self):
        base = [0x1000000, 0x100000, 0x200000, 0x300000, 0x100000, LAYOUT]
        bad = ((0, 0xffffffffffffffff), (1, 0x4000), (1, 0x100001),
               (2, 0), (2, 1 << 32), (3, 0x200000), (3, 0xfffffffffffff800),
               (4, 1 << 32))
        for index, value in bad:
            candidate = base[:]
            candidate[index] = value
            with self.subTest(index=index, value=value), self.assertRaises(ValueError):
                disk.header(*candidate)
        with self.assertRaises(ValueError):
            disk.header(*base[:5], dict(LAYOUT, kernel_data_start=0x180000))

    def system(self, directory):
        directory.mkdir()
        boot = bytearray(512)
        boot[-2:] = b'\x55\xaa'
        files = {'boot_sector_disk.bin': bytes(boot), 'kernel_loader_disk.bin': b'\xeb\x04XOS2' + bytes(512),
                 'kernel_boot.elf': b'\x7fELF' + bytes(2 * 1024 * 1024 - 4)}
        for name, content in files.items():
            (directory / name).write_bytes(content)
        manifest = {'disk_boot_profile': 'bios_edd_xosboot1', 'build_id': 'host_fixture_only',
                    'boot_kernel': 'kernel_boot.elf', 'kernel_layout': LAYOUT,
                    'artifacts': {name: {'bytes': len(content),
                                         'sha256': hashlib.sha256(content).hexdigest()}
                                  for name, content in files.items()}}
        (directory / 'manifest.json').write_text(json.dumps(manifest))

    def test_bounded_copy_and_exact_extents(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            system, output, payload = root / 'system', root / 'disk.img', root / 'payload'
            self.system(system)
            with payload.open('wb') as stream:
                for _ in range(40):
                    stream.write(b'P' * (1 << 20))
                stream.write(b'end')
            tracemalloc.start()
            receipt = disk.build(system, output, payload)
            _, peak = tracemalloc.get_traced_memory()
            tracemalloc.stop()
            self.assertLess(peak, 4 << 20)
            self.assertEqual(output.stat().st_size, receipt['image']['bytes'])
            with output.open('rb') as stream:
                stream.seek(receipt['payload']['offset'] + receipt['payload']['bytes'] - 3)
                self.assertEqual(stream.read(3), b'end')
                stream.seek(512)
                value = stream.read(512)
                self.assertEqual(sum(struct.unpack('<128I', value)) & 0xffffffff, 0)
            self.assertEqual(receipt['payload']['sha256'], disk.digest(payload))

    def test_changed_input_preserves_existing_output(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            system, output = root / 'system', root / 'disk.img'
            self.system(system)
            output.write_bytes(b'keep-original')
            (system / 'kernel_boot.elf').write_bytes(b'changed')
            with self.assertRaises(ValueError):
                disk.build(system, output)
            self.assertEqual(output.read_bytes(), b'keep-original')
            self.assertFalse(list(root.glob('disk.img.*.tmp')))

    def test_manifest_identity_survives_input_capture_race(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            system, output = root / 'system', root / 'disk.img'
            self.system(system)
            output.write_bytes(b'keep-original')
            original = disk.checked_source

            def change_after_admission(directory, manifest, name):
                source = original(directory, manifest, name)
                if name == 'kernel_loader_disk.bin':
                    with (directory / 'kernel_boot.elf').open('r+b') as stream:
                        stream.write(b'!')
                return source

            with mock.patch.object(disk, 'checked_source', side_effect=change_after_admission):
                with self.assertRaises(ValueError):
                    disk.build(system, output)
            self.assertEqual(output.read_bytes(), b'keep-original')
            self.assertFalse(list(root.glob('disk.img.*.tmp')))

    def test_manifest_change_before_publication_preserves_output(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            system, output = root / 'system', root / 'disk.img'
            self.system(system)
            output.write_bytes(b'keep-original')
            original = disk.copy_source

            def change_after_copy(stream, source, size, sha):
                original(stream, source, size, sha)
                if source.name == 'kernel_boot.elf':
                    with (system / 'manifest.json').open('a') as changed:
                        changed.write(' ')

            with mock.patch.object(disk, 'copy_source', side_effect=change_after_copy):
                with self.assertRaises(ValueError):
                    disk.build(system, output)
            self.assertEqual(output.read_bytes(), b'keep-original')
            self.assertFalse(list(root.glob('disk.img.*.tmp')))

    def test_payload_keeps_its_first_captured_identity(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            system, output, payload = root / 'system', root / 'disk.img', root / 'payload'
            self.system(system)
            output.write_bytes(b'keep-original')
            payload.write_bytes(b'original-payload')
            original = disk.digest
            captured = False

            def change_after_capture(path):
                nonlocal captured
                result = original(path)
                if Path(path).resolve() == payload.resolve() and not captured:
                    captured = True
                    payload.write_bytes(b'modified-payload')
                return result

            with mock.patch.object(disk, 'digest', side_effect=change_after_capture):
                with self.assertRaises(ValueError):
                    disk.build(system, output, payload)
            self.assertTrue(captured)
            self.assertEqual(output.read_bytes(), b'keep-original')
            self.assertFalse(list(root.glob('disk.img.*.tmp')))

    def test_single_disk_partition_and_stream_reference(self):
        from xypm_image import Disk
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            system, output, payload = root / 'system', root / 'disk.img', root / 'payload'
            self.system(system)
            payload.write_bytes(b'\x7fELF' + bytes(range(256)) * 1024 + b'end')
            receipt = disk.build(system, output, payload, data_mib=512, stream_payload=True)
            with output.open('rb') as stream:
                mbr = stream.read(512)
                self.assertEqual(mbr[446:450], b'\x80\xfe\xff\xff')
                self.assertEqual(mbr[450], 0x0c)
                self.assertEqual(mbr[462:510], bytes(48))
                start, length = struct.unpack_from('<II', mbr, 454)
                self.assertEqual(start * 512, receipt['data_partition']['offset'])
                self.assertEqual(length * 512, 512 << 20)
                value = stream.read(512)
                self.assertEqual(struct.unpack_from('<I', value, 8)[0], 2)
                self.assertEqual(struct.unpack_from('<QQQ', value, 40), (0, 128, 1))
                self.assertEqual(sum(struct.unpack('<128I', value)) & 0xffffffff, 0)
                reference = value[128:256]
                self.assertEqual(reference[:8], b'XOSBREF1')
                self.assertEqual(reference[32:64].hex(), disk.digest(payload))
                self.assertEqual(reference[64:].rstrip(b'\0').decode(), disk.REFERENCE_PATH)
                stream.seek(start * 512 + 28)
                self.assertEqual(struct.unpack('<I', stream.read(4))[0], start)
                stream.seek(receipt['kernel']['offset'])
                self.assertEqual(stream.read(4), b'\x7fELF')
            with Disk(output, root) as filesystem:
                self.assertEqual(disk.digest(filesystem.export(disk.REFERENCE_PATH)), disk.digest(payload))
                filesystem.command('mkdir', '/persist')
                filesystem.command('import', '/persist/probe.bin', payload)
                filesystem.command('sync')
            with Disk(output, root, read_only=True) as filesystem:
                self.assertEqual(disk.digest(filesystem.export('/persist/probe.bin')), disk.digest(payload))
            self.assertTrue(receipt['payload']['file_backed'])


if __name__ == '__main__':
    unittest.main(verbosity=2)
