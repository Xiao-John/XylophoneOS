#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Reject misleading guest evidence before spending time on the QEMU matrix."""
import json
from pathlib import Path
import struct
import tempfile
import unittest

import foundation_memory_guest as runner
from report_manifest_check import check_reports

BUILD = '1234567890abcdef'
LOW = (b'[physical-memory] high_page=pass minimum=0x20000000 '
       b'physical=0x20001000 managed_bytes=1073000000 metadata_bytes=1100000\r\n')
HIGH = (b'[physical-memory] high_page=pass minimum=0x100000000 '
        b'physical=0x100001000 managed_bytes=5368000000 metadata_bytes=5500000\r\n')
SKIP = (b'[physical-memory] high_page=skip minimum=0x100000000 '
        b'reason=no_free_RAM_in_range\r\n')
BOOT = b'[boot] event=kernel_enter arch=x86_64 build=' + BUILD.encode() + b'\r\n'
VM = b'[vm] event=self_check result=pass address=0x40000000 physical=0x123000\r\n'
PROBE_CREATED = b'[task] event=created pid=5 name=probe\r\n'
PROBE_FAULT = (b'[task] event=fault pid=5 vector=14 rip=0x0000000040000060 '
               b'cr2=0x0000000000100000 result=killed tid=5\r\n')


class EvidenceChecks(unittest.TestCase):
    def test_exact_two_profiles(self):
        one = runner.high_memory_records(BOOT + LOW + SKIP + VM, BUILD, ('pass', 'skip'))
        five = runner.high_memory_records(BOOT + LOW + HIGH + VM, BUILD, ('pass', 'pass'))
        self.assertEqual(one[1]['status'], 'skip')
        self.assertGreaterEqual(five[1]['physical'], 4 << 30)

    def test_false_positive_markers_rejected(self):
        valid = BOOT + LOW + SKIP + VM
        mutations = (
            valid.replace(BUILD.encode(), b'ffffffffffffffff'),
            valid + BOOT, valid + LOW, valid.replace(SKIP, b''),
            valid.replace(b'physical=0x20001000', b'physical=0x1000'),
            valid.replace(b'physical=0x20001000', b'physical=0x20001001'),
            valid.replace(b'high_page=pass', b'high_page=fail'),
            valid.replace(b'no_free_RAM_in_range', b'unsupported'),
            valid.replace(SKIP, HIGH), valid.replace(VM, b''),
            valid + b'[panic] vector=14\r\n',
            valid + b'[task] event=fault pid=9 vector=14\r\n',
        )
        for index, output in enumerate(mutations):
            with self.subTest(index=index), self.assertRaises(AssertionError):
                runner.high_memory_records(output, BUILD, ('pass', 'skip'))
        with self.assertRaises(AssertionError):
            runner.high_memory_records(valid, BUILD, ('pass', 'pass'))

    def test_full_and_dirty_expected_pixels(self):
        pixels = runner.expected_framebuffer()
        self.assertEqual(len(pixels), 1920000)

        def pixel(x, y):
            return struct.unpack_from('<I', pixels, (y * 800 + x) * 4)[0]

        self.assertEqual(pixel(0, 0), 0x102030)
        self.assertEqual(pixel(4, 4), 0xabcdef)
        self.assertEqual(pixel(15, 15), 0xabcdef)
        self.assertEqual(pixel(16, 15), 0x102030)
        self.assertEqual(pixel(40, 120), 0xe74c3c)
        self.assertEqual(pixel(585, 275), 0xec70a6)
        self.assertEqual(pixel(585, 276), 0x102030)

    def test_only_exact_bound_startup_probe_fault_allowed(self):
        valid = PROBE_CREATED + b'xos64> run\r\n' + PROBE_FAULT + b'xsh> '
        self.assertEqual(runner.no_guest_faults(valid), 1)
        self.assertEqual(runner.no_guest_faults(PROBE_CREATED + b'xsh> '), 0)
        mutations = (
            valid.replace(PROBE_CREATED, b''),
            valid.replace(b'name=probe', b'name=gfxdemo'),
            PROBE_CREATED + valid,
            valid.replace(b'event=fault pid=5', b'event=fault pid=9'),
            valid.replace(b'tid=5', b'tid=6'),
            valid.replace(b'vector=14', b'vector=6'),
            valid.replace(b'rip=0x0000000040000060', b'rip=0x0000000040000061'),
            valid.replace(b'cr2=0x0000000000100000', b'cr2=0x0000000000100001'),
            valid.replace(b'result=killed', b'result=halt'),
            valid + PROBE_FAULT,
            PROBE_CREATED + b'xsh> ' + PROBE_FAULT,
            PROBE_FAULT + PROBE_CREATED + b'xsh> ',
            valid.replace(b'xsh> ', b''),
            valid + b'[task] event=fault pid=9 vector=14\r\n',
            valid + b'[panic] vector=14\r\n',
        )
        for index, output in enumerate(mutations):
            with self.subTest(index=index), self.assertRaises(AssertionError):
                runner.no_guest_faults(output)

    def test_source_set_and_artifact_changes_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / 'source'
            system = Path(temporary) / 'system'
            root.mkdir()
            system.mkdir()
            for name in ('Makefile', 'VERSION', 'LICENSE', 'NOTICE'):
                (root / name).write_text(name + '\n')
            (root / 'tests').mkdir()
            (root / 'tests/fixture.py').write_text('fixture = 1\n')
            image = system / 'xos-install.iso'
            image.write_bytes(b'host evidence fixture, not an ISO')
            manifest = {'build_id': BUILD, 'source_sha256': BUILD + '0' * 48,
                        'sources': runner.source_hashes(root),
                        'artifacts': {image.name: {'bytes': image.stat().st_size,
                                                   'sha256': runner.sha(image)}}}
            manifest_path = system / 'manifest.json'
            manifest_path.write_text(json.dumps(manifest))
            binding = runner.verify_system(system, root)
            self.assertEqual(binding['verified_source_files'], 5)
            added = root / 'tests/added.py'
            added.write_text('new = 1\n')
            with self.assertRaises(AssertionError):
                runner.verify_system(system, root)
            added.unlink()
            (root / 'tests/fixture.py').unlink()
            with self.assertRaises(AssertionError):
                runner.verify_system(system, root)
            (root / 'tests/fixture.py').write_text('fixture = 1\n')
            image.write_bytes(b'changed')
            with self.assertRaises(AssertionError):
                runner.verify_system(system, root)
            with self.assertRaises(AssertionError):
                runner.bound_file(system, '../source/VERSION')

    def test_failure_receipt_has_one_flat_manifest(self):
        with tempfile.TemporaryDirectory() as temporary:
            reports = Path(temporary)
            output = reports / 'run'
            output.mkdir()
            (output / '1g_serial.log').write_bytes(b'[panic] vector=14\r\n')
            runner.write_report(output, {'status': 'failed', 'profiles': []}, {}, {})
            checked = check_reports(reports)
            self.assertEqual(checked['status'], 'passed', checked)
            self.assertEqual(checked['compliant'], ['run'])
            self.assertEqual(set(json.loads((output / 'manifest.json').read_text())['files']),
                             {'report.json', '1g_serial.log'})
            self.assertNotIn('sha256', (output / 'report.json').read_text())


if __name__ == '__main__':
    unittest.main()
