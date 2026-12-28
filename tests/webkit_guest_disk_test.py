#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Use real FatFs imports on disposable sparse work disks. Never boot QEMU."""

from contextlib import redirect_stderr, redirect_stdout
from hashlib import sha256
from io import StringIO
import json
import os
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch

import webkit_guest_disk as reader
import webkit_local_page_guest as page
import work_disk


class guest_disk_tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Build the same host tool as transfer() in an isolated cache.
        cls.root = Path(cls.enterClassContext(TemporaryDirectory(prefix='xos_disk_tests_')))
        for name in ('scripts/work_disk_host.cpp', 'src/third_party/fatfs',
                     'src/user/services/fatfs_unicode.cpp', 'src/shared/include/xos'):
            link = cls.root / name
            link.parent.mkdir(exist_ok=True, parents=True)
            link.symlink_to(work_disk.ROOT / name)
        cls.enterClassContext(patch.object(work_disk, 'ROOT', cls.root))
        cls.enterClassContext(patch.dict(os.environ, TMPDIR=str(cls.root)))
        work_disk.host_tool()

    def setUp(self):
        self.work = Path(self.enterContext(TemporaryDirectory(dir=self.root)))
        self.disk = self.work / 'work.img'
        self.probe = self.work / 'local_page.elf'
        self.probe.write_bytes(b'\x7fELF' + bytes(range(251)) * 41)

    def stage(self, names=reader.page_paths):
        page.create_fat32(self.disk, 512)
        expected = {}
        for i, path in enumerate(names):
            source = self.probe
            if i:
                source = self.work / path[1:]
                source.write_bytes((path.encode() + b'\n') * 550)
            work_disk.transfer(self.disk, 'import', path, source)
            expected[path] = (source.stat().st_size, page.digest(source))
        self.expected = expected
        with self.disk.open('rb') as stream:
            self.fat = 32 * 512
            stream.seek(36)
            length = struct.unpack('<I', stream.read(4))[0] * 512
            self.mirror = self.fat + length
            self.root_offset = self.mirror + length
            stream.seek(self.root_offset)
            root = stream.read(160)
            self.first = struct.unpack_from('<H', root, 26)[0]
            stream.seek(self.fat + self.first * 4)
            self.second = struct.unpack('<I', stream.read(4))[0]

    def corrupt(self, edits, reason):
        saved = []
        with self.disk.open('r+b') as stream:
            for offset, data in edits:
                stream.seek(offset)
                saved.append((offset, stream.read(len(data))))
                stream.seek(offset)
                stream.write(data)
            stream.flush()
            try:
                with self.assertRaisesRegex(ValueError, reason):
                    reader.fat_readback(self.disk, self.expected)
            finally:
                for offset, data in saved:
                    stream.seek(offset)
                    stream.write(data)

    def links(self, cluster, value):
        return [(base + cluster * 4, struct.pack('<I', value)) for base in (self.fat, self.mirror)]

    def test_probe_chain_and_extra_file(self):
        self.stage(('/PROBE.ELF',))
        self.assertEqual(reader.fat_readback(self.disk, self.expected),
                         {'/PROBE.ELF': page.digest(self.probe)})
        work_disk.transfer(self.disk, 'import', '/OTHER.ELF', self.probe)
        with self.assertRaisesRegex(ValueError, 'directory entry'):
            reader.fat_readback(self.disk, self.expected)

    def test_offline_probe_requires_the_bound_font_in_order(self):
        self.stage((reader.probe_path, reader.font_path))
        self.assertEqual(reader.fat_readback(self.disk, self.expected),
                         {name: value[1] for name, value in self.expected.items()})
        with self.assertRaisesRegex(ValueError, 'order'):
            reader.fat_readback(self.disk, dict(reversed(list(self.expected.items()))))
        size, _ = self.expected[reader.font_path]
        self.expected[reader.font_path] = (size, '0' * 64)
        with self.assertRaisesRegex(ValueError, 'digest differs for /DEJAVU.TTF'):
            reader.fat_readback(self.disk, self.expected)

    def test_viewport_checks_both_font_and_html(self):
        self.stage((reader.probe_path, reader.font_path, reader.viewport_path))
        self.assertEqual(reader.fat_readback(self.disk, self.expected),
                         {name: value[1] for name, value in self.expected.items()})
        size, _ = self.expected[reader.viewport_path]
        self.expected[reader.viewport_path] = (size, '0' * 64)
        with self.assertRaisesRegex(ValueError, 'digest differs for /VIEW.HTM'):
            reader.fat_readback(self.disk, self.expected)

    def test_page_multicluster_and_all_input_bindings(self):
        self.stage()
        self.assertEqual(list(self.expected), ['/PAGE.ELF', '/PAGE.HTML', '/WRONG.HTML'])
        self.assertTrue(all(size > 4096 for size, _ in self.expected.values()))
        self.assertEqual(reader.fat_readback(self.disk, self.expected),
                         {path: digest for path, (_, digest) in self.expected.items()})
        for name, (size, digest) in self.expected.items():
            with self.subTest(name=name):
                for value in ((size + 1, digest), (size, '0' * 64)):
                    with self.assertRaisesRegex(ValueError, name):
                        reader.fat_readback(self.disk, {**self.expected, name: value})
        for invalid in ({}, dict(reversed(self.expected.items())),
                        {**self.expected, '/ANOTHER': (1, '0' * 64)}):
            with self.assertRaisesRegex(ValueError, 'paths'):
                reader.fat_readback(self.disk, invalid)

    def test_payload_bytes_and_fat32_directory(self):
        self.stage()
        for offset in (0, 11, 12, 32, 33, 45, 64, 96, 109, 128, 192):
            with self.subTest(offset=offset):
                self.corrupt([(self.root_offset + offset, b'\x7f')], 'name|directory')
        self.corrupt([(self.root_offset + 28, struct.pack('<I', 0))], 'size')
        self.corrupt([(self.root_offset + (self.second - 2) * 4096, b'\xff')], 'digest')

    def test_chains_cannot_share_or_revisit_clusters(self):
        self.stage()
        self.corrupt([(self.root_offset + 64 + 26, struct.pack('<H', self.first))], 'shared')
        self.corrupt(self.links(self.first, self.first), 'shared')
        self.corrupt(self.links(self.first, 0), 'free')
        self.corrupt(self.links(self.first, 2), 'outside')
        self.corrupt(self.links(self.first, 0x0fffffff), 'outside')
        self.corrupt(self.links(self.first, 131071), 'outside')
        self.corrupt(self.links(200, 0x0fffffff), 'unused')
        with self.disk.open('rb') as stream:
            stream.seek(self.fat + self.second * 4)
            last = struct.unpack('<I', stream.read(4))[0]
        self.corrupt(self.links(last, self.first), 'chain end')

    def test_non_contiguous_high_cluster(self):
        self.stage()
        high = 65542
        with self.disk.open('r+b') as stream:
            stream.seek(self.fat + self.second * 4)
            following = struct.unpack('<I', stream.read(4))[0]
            stream.seek(self.root_offset + (self.second - 2) * 4096)
            data = stream.read(4096)
            stream.seek(self.root_offset + (high - 2) * 4096)
            stream.write(data)
            for offset, data in self.links(self.first, high) + self.links(high, following) + self.links(self.second, 0):
                stream.seek(offset)
                stream.write(data)
        self.assertEqual(reader.fat_readback(self.disk, self.expected)['/PAGE.ELF'], page.digest(self.probe))

    def test_geometry_copies_root_and_truncation(self):
        self.stage()
        for offset in (0, 12, 13, 14, 16, 32, 36, 44, 82, 510):
            with self.subTest(offset=offset):
                self.corrupt([(offset, b'\x7f'), (6 * 512 + offset, b'\x7f')], 'geometry')
        self.corrupt([(6 * 512 + 12, b'\x7f')], 'backup')
        self.corrupt([(self.mirror + 4 * self.first, b'\x7f')], 'copies')
        self.corrupt(self.links(2, 3), 'root chain')
        with self.disk.open('r+b') as stream:
            stream.truncate(self.root_offset + 4097)
        with self.assertRaisesRegex(ValueError, 'geometry|truncated'):
            reader.fat_readback(self.disk, self.expected)

    def run_page(self, *, timeout=None, negative_exit=11, positive_marker=True, changed_resources=False,
                 script=None):
        image = self.work / 'xos-install.iso'
        image.write_bytes(b'test')
        manifest = {'build_id': 'unit', 'artifacts': {image.name: {'sha256': page.digest(image)}}}
        (self.work / 'manifest.json').write_text(json.dumps(manifest))
        (self.work / 'local_page_link.json').write_text('{}')
        inputs = {'elf_sha256': page.digest(self.probe), 'html_sha256': page.digest(page.FIXTURES / 'local_page.html')}
        out = self.work / 'report'
        args = ['page', '--system', str(self.work), '--target', str(self.work), '--sdk-kit', str(self.work),
                '--output', str(out)]
        if timeout is not None:
            args.extend(('--timeout', str(timeout)))
        positive = (page.MARKER + b'\r\n' if positive_marker else b'') + b'[wait] pid=4 kind=exited code=0\r\n'
        negative = f'[wait] pid=5 kind=exited code={negative_exit}\r\n'.encode()
        before = (1000, 3, 1)
        after = (999, 3, 1) if changed_resources else before
        outputs = [b'', positive, negative]
        readings = [before, before, after]
        paths = list(reader.page_paths)
        if script is not None:
            args.extend(('--platform-target', str(self.work)))
            font = self.work / page.build_platform.font_name
            font.write_bytes(b'offline font')
            inputs['offline_platform'] = {'font_sha256': page.digest(font)}
            paths.append(reader.font_path)
            outputs.append(script + b'\r\n[wait] pid=6 kind=exited code=0\r\n')
            readings.append(after)
        fake = Mock(command=['qemu'], output=b''.join(outputs))
        with (patch.object(sys, 'argv', args), patch.object(page, 'verify_link', return_value=inputs),
              patch.object(page, 'transfer', wraps=work_disk.transfer) as transfer,
              patch.object(page, 'Guest', return_value=fake) as boot,
              patch.object(page.subprocess, 'check_output', return_value='mock QEMU'),
              patch.object(page, 'command', side_effect=outputs) as commands,
              patch.object(page, 'send_bytes'), patch.object(page, 'resources', side_effect=readings),
              redirect_stdout(StringIO())):
            fake.close.side_effect = lambda: self.assertTrue(boot.call_args.kwargs['work_disk'].is_file())
            if negative_exit != 11 or not positive_marker or changed_resources or script not in (None, page.SCRIPT_MARKER):
                with self.assertRaisesRegex(AssertionError, 'Unexpected WebCore page'):
                    page.main()
            else:
                page.main()
            self.assertEqual([call.args[1:3] for call in transfer.call_args_list],
                             [('import', path) for path in paths])
            if script is not None:
                self.assertEqual(commands.call_args.args[1], 'exec-file /PAGE.ELF /PAGE.HTML --script')
            fake.close.assert_called_once()
            self.assertFalse(boot.call_args.kwargs['work_disk'].exists())
            for call in commands.call_args_list[1:]:
                self.assertEqual(call.kwargs['timeout'], timeout or 120)
        return json.loads((out / 'report.json').read_text())

    def test_page_imports_once_and_checks_both_results(self):
        report = self.run_page()
        self.assertEqual(report['status'], 'passed_subset')
        self.assertEqual(report['timeout_seconds'], 120)
        self.assertEqual([c['exit_codes'] for c in report['checks']], [[0], [11]])
        self.assertEqual([c['marker_count'] for c in report['checks']], [1, 0])
        self.assertEqual(set(report['fat_readback_sha256']), set(reader.page_paths))

    def test_page_longer_timeout_still_requires_negative_result(self):
        self.assertEqual(self.run_page(timeout=600, negative_exit=0)['status'], 'failed')

    def test_page_rejects_missing_positive_marker(self):
        self.assertEqual(self.run_page(positive_marker=False)['status'], 'failed')

    def test_page_rejects_resource_change(self):
        self.assertEqual(self.run_page(changed_resources=True)['status'], 'failed')

    def test_offline_script_has_its_own_marker_exit_and_font(self):
        report = self.run_page(script=page.SCRIPT_MARKER)
        self.assertEqual(report['status'], 'passed_subset')
        self.assertEqual([c['exit_codes'] for c in report['checks']], [[0], [11], [0]])
        self.assertEqual([c['marker_count'] for c in report['checks']], [1, 0, 1])
        self.assertEqual(report['checks'][2]['argument'], '--script')
        self.assertIn(reader.font_path, report['fat_readback_sha256'])

    def test_script_rejects_regular_marker(self):
        self.assertEqual(self.run_page(script=page.MARKER)['status'], 'failed')

    def test_script_rejects_multiple_markers(self):
        self.assertEqual(self.run_page(script=page.SCRIPT_MARKER + b'\n' + page.SCRIPT_MARKER)['status'], 'failed')

    def test_script_rejects_an_extra_wait(self):
        extra = page.SCRIPT_MARKER + b'\n[wait] pid=7 kind=faulted'
        self.assertEqual(self.run_page(script=extra)['status'], 'failed')

    def test_timeout_out_of_bounds(self):
        for value in (119, 601):
            with self.subTest(timeout=value), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                self.run_page(timeout=value)


if __name__ == '__main__':
    unittest.main()
