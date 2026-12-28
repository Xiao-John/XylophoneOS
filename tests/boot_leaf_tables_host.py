#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the BIOS page walk used by kernel_smoke without starting a VM."""
import struct
import unittest

from kernel_smoke import bootstrap_tables, kernel_permissions


class boot_leaf_tables(unittest.TestCase):
    def setUp(self):
        # The third table covers the end of BSS, the stack and the bootstrap tables.
        self.layout = {"kernel_bootstrap_tables": 0x40d000, "kernel_memory_end": 0x411000}
        self.tables = bytearray(0x3000)
        struct.pack_into("<Q", self.tables, 0, 0x2023)
        struct.pack_into("<Q", self.tables, 4096, 0x3023)
        struct.pack_into("<3Q", self.tables, 8192, 0x40d023, 0x40e023, 0x40f023)
        self.symbols = {"kernel_start": 0x100000, "kernel_end": 0x411000,
                        "rodata_start": 0x151000, "data_start": 0x227000}
        self.leaves = [0] * (3 * 512)
        for address in range(0x100000, 0x411000, 4096):
            flags = 1 if address < 0x151000 else (1 << 63) | (1 if address < 0x227000 else 3)
            self.leaves[address // 4096] = address | flags

    def test_linked_extent(self):
        _, count = bootstrap_tables(self.tables, self.layout)
        self.assertEqual(count, 3)
        kernel_permissions(self.leaves, self.symbols)

    def test_bad_directory(self):
        for offset, value in ((0, 0), (4096, 0x3083), (8192, 0x10003), (8200, 0x40e007),
                              (8208, 0x40f083), (8208, 0x40f003 | (1 << 63))):
            with self.subTest(offset=offset, value=value):
                data = self.tables.copy()
                struct.pack_into("<Q", data, offset, value)
                with self.assertRaises(AssertionError):
                    bootstrap_tables(data, self.layout)
        for base in (0x40d001, 0x410000):
            with self.assertRaises(AssertionError):
                bootstrap_tables(self.tables, dict(self.layout, kernel_bootstrap_tables=base))

    def test_bad_leaf(self):
        for address, mask in ((0, 1), (0x100000, 2), (0x101000, 4), (0x151000, 1 << 63),
                              (0x200000, 1), (0x227000, 2), (0x408000, 4096), (0x410000, 1 << 63)):
            with self.subTest(address=address, mask=mask):
                data = self.leaves.copy()
                data[address // 4096] ^= mask
                with self.assertRaises(AssertionError):
                    kernel_permissions(data, self.symbols)


if __name__ == "__main__":
    unittest.main()
