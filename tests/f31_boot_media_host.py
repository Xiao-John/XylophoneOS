#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the native BIOS media fixture against the existing ISO builder."""
import os
from pathlib import Path
import resource
import signal
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'tests/fixtures/f31_native_rebuild/boot_media.c'


def kernel_image():
    data = bytearray(0x4000)
    struct.pack_into('<16sHHIQQQIHHHHHH', data, 0, b'\x7fELF\x02\x01\x01', 2, 62, 1,
                     0x100000, 64, 0x3200, 0, 64, 56, 3, 64, 3, 1)
    for i, flags in enumerate((5, 4, 6)):
        address = 0x100000 + i * 4096
        struct.pack_into('<IIQQQQQQ', data, 64 + 56 * i, 1, flags, (i + 1) * 4096,
                         address, address, 256, 0x4000 if i == 2 else 256, 4096)
    names = b'\0.shstrtab\0.bootstrap_tables\0'
    data[0x3400:0x3400 + len(names)] = names
    struct.pack_into('<IIQQQQIIQQ', data, 0x3240, 1, 3, 0, 0, 0x3400, len(names), 0, 0, 1, 0)
    struct.pack_into('<IIQQQQIIQQ', data, 0x3280, 11, 8, 3, 0x104000, 0x3100, 0x2000, 0, 0, 1, 0)
    return data


class native_boot_media(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        scratch = tempfile.TemporaryDirectory()
        cls.addClassCleanup(scratch.cleanup)
        cls.builder = Path(scratch.name) / 'boot_media'
        flags = os.environ.get('F31_SANITIZERS')
        extra = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if flags else []
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c17', '-O1', '-Wall', '-Wextra',
                        '-Werror', '-Wshadow', '-Wconversion', '-pedantic', *extra, SOURCE,
                        '-o', cls.builder], check=True)

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.folder = Path(scratch.name)
        self.kernel = self.folder / 'kernel.elf'
        self.output = self.folder / 'result'
        self.boot = self.folder / 'sector'
        self.loader = self.folder / 'loader'
        self.kernel.write_bytes(kernel_image())
        self.boot.write_bytes(bytes(510) + b'\x55\xaa')
        self.loader.write_bytes(b'\xeb\x04XOS2' + b'L' * 6123)

    def build(self, *args, reject=False):
        result = subprocess.run([self.builder, *args, self.output], capture_output=True, text=True)
        self.assertEqual(result.returncode, int(reject), result.stderr)
        self.assertNotIn('runtime error', result.stderr)
        if reject:
            self.assertTrue(result.stderr.startswith('boot-media: '), result.stderr)

    def test_layout(self):
        self.build('layout', self.kernel)
        self.assertEqual(self.output.read_text(), '''%define kernel_load_address 1048576
%define kernel_memory_end 1073152
%define kernel_rodata_start 1052672
%define kernel_data_start 1056768
%define kernel_bootstrap_tables 1064960
%define kernel_elf_bytes 16384
%define kernel_file_bytes 8448
%define kernel_disk_sectors 17
%define iso_file_max_bytes 4294965248
''')

    def test_iso_matches_production(self):
        empty = self.folder / 'empty.bin'
        empty.write_bytes(b'')
        reference = self.folder / 'reference.iso'
        for tail in (b'', b'\x9e' * 511, b'k' * 2049):
            with self.subTest(extra_bytes=len(tail)):
                self.kernel.write_bytes(kernel_image() + tail)
                self.build('iso', self.kernel, self.boot, self.loader)
                subprocess.run([sys.executable, '-B', ROOT / 'scripts/make_iso.py',
                                '--boot', self.boot, '--loader', self.loader,
                                '--loader-slot', '16384', '--kernel', empty,
                                '--file', 'KERNEL.ELF=' + str(self.kernel), '--output', reference],
                               check=True, stdout=subprocess.DEVNULL)
                self.assertEqual(self.output.read_bytes(), reference.read_bytes())
                self.output.unlink()

    def test_malformed_elf(self):
        for label, offset, value in (
            ('wrong machine', 18, 183), ('bad entry', 24, 0x100001),
            ('unbounded phdr', 32, 0xfffffff0), ('upper bits', 36, 1),
            ('writable text', 68, 7), ('past EOF', 72, 0x7000),
            ('overlap', 64 + 56 + 8, 4096), ('truncated names', 0x3240 + 32, 27),
            ('missing tables', 0x3280, 1), ('wrong reservation', 0x3280 + 32, 0x1000),
            ('tables outside data', 0x3280 + 16, 0x200000),
        ):
            with self.subTest(label=label):
                data = kernel_image()
                struct.pack_into('<I', data, offset, value)
                self.kernel.write_bytes(data)
                self.build('layout', self.kernel, reject=True)
                self.assertFalse(self.output.exists())

    def test_stage_limits(self):
        for source, data in ((self.boot, bytes(512)), (self.boot, self.boot.read_bytes() + b'x'),
                             (self.loader, b'bad'), (self.loader, b'\xeb\x04XOS2' + bytes(16384))):
            previous = source.read_bytes()
            source.write_bytes(data)
            self.build('iso', self.kernel, self.boot, self.loader, reject=True)
            self.assertFalse(self.output.exists())
            source.write_bytes(previous)

    def test_no_overwrite(self):
        self.output.write_bytes(b'preserve')
        self.build('layout', self.kernel, reject=True)
        self.assertEqual(self.output.read_bytes(), b'preserve')

    def test_partial_output_removed(self):
        def short_write():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (64, 64))

        for args in (('layout', self.kernel), ('iso', self.kernel, self.boot, self.loader)):
            with self.subTest(mode=args[0]):
                result = subprocess.run([self.builder, *args, self.output], capture_output=True,
                                        text=True, preexec_fn=short_write)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertTrue(result.stderr.startswith('boot-media: '), result.stderr)
                self.assertNotIn('runtime error', result.stderr)
                self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()
