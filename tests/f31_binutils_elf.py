#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the Binutils Seed gate against empty and populated PT_TLS headers."""
import contextlib
import io
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from build_binutils import TOOLS, inspect_tools


def image(file_bytes, memory_bytes):
    data = bytearray(512)
    base = 0x40000000
    struct.pack_into('<16sHHIQQQIHHHHHH', data, 0, b'\x7fELF\x02\x01\x01', 2, 62, 1,
                     base + 256, 64, 0, 0, 64, 56, 2, 0, 0, 0)
    struct.pack_into('<IIQQQQQQ', data, 64, 1, 5, 0, base, base, len(data), len(data), 4096)
    # The current SDK emits a read-only, address-zero marker with no section.
    offset, address = (0, 0) if not memory_bytes else (320, base + 320)
    struct.pack_into('<IIQQQQQQ', data, 120, 7, 4, offset, address, address,
                     file_bytes, memory_bytes, 8)
    return data


class BinutilsElf(unittest.TestCase):
    def inspect(self, filesz, memsz):
        readelf = shutil.which('x86_64-elf-readelf') or shutil.which('readelf')
        self.assertIsNotNone(readelf, 'GNU readelf required')
        with tempfile.TemporaryDirectory() as temp, contextlib.redirect_stdout(io.StringIO()):
            root = Path(temp)
            (root / 'usr/bin').mkdir(parents=True)
            for name in TOOLS:
                (root / 'usr/bin' / ('x86_64-elf-' + name)).write_bytes(image(filesz, memsz))
            return inspect_tools(root, readelf)

    def test_empty_marker(self):
        self.assertEqual(set(self.inspect(0, 0)), set(TOOLS))

    def test_initialized_template(self):
        with self.assertRaisesRegex(RuntimeError, 'unsupported thread-local storage'):
            self.inspect(8, 8)

    def test_zero_fill_template(self):
        with self.assertRaisesRegex(RuntimeError, 'unsupported thread-local storage'):
            self.inspect(0, 8)

    def test_invalid_size(self):
        with self.assertRaisesRegex(ValueError, 'invalid TLS bounds'):
            self.inspect(16, 8)


if __name__ == '__main__':
    unittest.main()
