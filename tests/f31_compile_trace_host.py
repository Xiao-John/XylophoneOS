#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Regression cases for native compiler serial replay."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from f31_compile_trace import replay, verify
from xypm_format import PackageError


class CompileTrace(unittest.TestCase):
    root = Path(__file__).resolve().parents[1] / 'docs/reports/f31_native_kernel_1228'

    def test_baseline(self):
        self.assertEqual(verify(self.root), ['unit_00.o', 'unit_01.o'])

    def test_ordered_checkpoints(self):
        first = self.root.parent / 'f31_compile_1228'
        second = self.root.parent / 'f31_core_1228'
        units = [f'unit_{n:02d}.o' for n in range(6)]
        self.assertEqual(verify(self.root, first), units[:4])
        self.assertEqual(verify(self.root, [first, second]), units)
        for paths in ([second], [first, first], [second, first]):
            with self.subTest(paths=paths), self.assertRaisesRegex(PackageError, 'parent disk'):
                verify(self.root, paths)

    def test_invalid_successor(self):
        first = self.root.parent / 'f31_compile_1228'
        second = self.root.parent / 'f31_core_1228'
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            name = 'compile_0_2_serial.txt'
            (folder / name).write_bytes((second / name).read_bytes())
            for marker, mutate in (
                    ('next disk', lambda d: d.update(disk_sha256=d['previous_disk'])),
                    ('next stage', lambda d: d['stage'].update(name='compile_0_3')),
                    ('prior object', lambda d: d['objects']['unit_02.o']['guest'].update(sha256='0' * 64)),
                    ('incomplete object', lambda d: d['objects'].pop('unit_04.o')),
                    ('host recipe', lambda d: d['objects']['unit_05.o']['host_recipe'].update(stripped_bytes=1)),
                    ('metadata', lambda d: d['objects']['unit_05.o']['guest'].update(sha256='bad')),
                    ('substitution', lambda d: d['objects']['unit_04.o'].update(bootstrap_id_offsets=[-1])),
                    ('bootstrap', lambda d: d['objects']['unit_02.o'].update(bootstrap_matches_guest=True))):
                with self.subTest(marker=marker):
                    delta = json.loads((second / 'progress.json').read_bytes())
                    mutate(delta)
                    (folder / 'progress.json').write_text(json.dumps(delta))
                    with self.assertRaisesRegex(PackageError, marker):
                        verify(self.root, [first, folder])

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
