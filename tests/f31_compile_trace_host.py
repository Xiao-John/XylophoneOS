#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Regression cases for native compiler serial replay."""
import json
from pathlib import Path
import unittest

from f31_compile_trace import replay, verify
from xypm_format import PackageError


class CompileTrace(unittest.TestCase):
    root = Path(__file__).resolve().parents[1] / 'docs/reports/f31_native_kernel_1228'

    def test_baseline(self):
        self.assertEqual(verify(self.root), ['unit_00.o', 'unit_01.o'])

    def test_mutated_trace(self):
        report = json.loads((self.root / 'checkpoint.json').read_bytes())
        raw = (self.root / 'compile_0_0_serial.txt').read_bytes()
        for original, altered in (
                (b'kernel_enter arch=x86_64', b'kernel_enter arch=other'),
                (b'u00.specs', b'u01.specs'),
                (b'boot_info.cpp', b'clock.cpp'),
                (b'pid=12 parent=11', b'pid=12 parent=10'),
                (b'reclaimed pid=13', b'reclaimed pid=12'),
                (b'pid=10 kind=exited code=0', b'pid=10 kind=exited code=1'),
                (b'free=129430 tasks=2', b'free=129429 tasks=2'),
                (b'[files] sync=ok', b'[files] sync=failed')):
            with self.subTest(original=original):
                self.assertIn(original, raw)
                with self.assertRaises(PackageError):
                    replay(report, report['stages'][1], raw.replace(original, altered, 1))


if __name__ == '__main__':
    unittest.main()
