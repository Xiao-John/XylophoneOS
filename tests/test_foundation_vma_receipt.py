# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host-only regression for portable commands in the VMA guest receipt."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

from check_public_evidence_paths import scan
import foundation_vma_capacity_guest as runner
from run_qemu import qemu_command


class VmaReceiptTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.system = self.root / 'system files'
        self.output = self.system / 'new output'
        self.scratch = self.system / 'scratch, disk'
        self.scratch.mkdir(parents=True)
        self.compiler = self.root / 'tool chain' / 'x86_64-elf-g++'
        self.qemu = self.root / 'emulator installation' / 'qemu-system-x86_64'
        self.guest = Mock(qmp_path=None, output=b'guest log\n')
        self.policy = {'anonymous_fragments': 256, 'other_fragments': 512}
        self.capacity = {'virtual_memory': self.policy}
        (self.system / 'manifest.json').write_text('{}')
        (self.system / 'xos-install.iso').write_bytes(b'fixture system')
        for include in ('sdk/include/xos', 'resource_include/xos'):
            header = self.system / include / 'resource_profile.h'
            header.parent.mkdir(parents=True)
            header.write_text('profile fixture')
        (self.system / 'sdk/manifest.json').write_text(json.dumps({'resource_capacity': self.capacity}))

    def receipt(self, *, compile_failed=False):
        def compile_fixture(arguments, **_):
            self.build_arguments = arguments
            if compile_failed:
                raise subprocess.CalledProcessError(1, arguments)
            Path(arguments[-1]).write_bytes(b'probe')

        def start_fixture(image, name, *, work_disk, iso, **_):
            self.disk = work_disk
            self.guest.command = qemu_command(image, iso=iso, work_disk=work_disk)
            return self.guest

        make_temporary = tempfile.TemporaryDirectory
        baseline = (42, 1, 0)
        output = (b'F07_VM_CAPACITY_OK anon=256 other=512 '
                  b'query=strict copyout=atomic fragments=exact hidden=preserved reclaim=ok\n'
                  b'kind=exited code=0\n')
        with (
            patch.object(sys, 'argv', ['vma-guest', '--system', str(self.system), '--output', str(self.output)]),
            patch.object(runner, 'bind_system', return_value={'build_id': 'fixture', 'resource_capacity': self.capacity}),
            patch.object(runner, 'tool', return_value=str(self.compiler)),
            patch.object(runner.subprocess, 'run', side_effect=compile_fixture),
            patch.object(runner.tempfile, 'TemporaryDirectory', side_effect=lambda **kw: make_temporary(dir=self.scratch, **kw)),
            patch('run_qemu.shutil.which', return_value=str(self.qemu)),
            patch.object(runner, 'Guest', side_effect=start_fixture),
            patch.object(runner, 'create_fat32'),
            patch.object(runner, 'transfer'),
            patch.object(runner, 'send_bytes'),
            patch.object(runner, 'pump'),
            patch.object(runner, 'resources', return_value=baseline),
            patch.object(runner, 'command', return_value=output),
            redirect_stdout(io.StringIO()),
        ):
            if compile_failed:
                with self.assertRaises(subprocess.CalledProcessError):
                    runner.main()
            else:
                runner.main()
        report = (self.output / 'report.json').read_bytes()
        findings = []
        scan(report, 'report.json', findings)
        self.assertEqual(findings, [])
        self.assertNotIn(str(self.root).encode(), report)
        return json.loads(report)

    def test_success_retains_options_and_portable_paths(self):
        report = self.receipt()
        self.assertEqual(report['status'], 'passed')
        self.assertEqual(report['policy'], self.policy)
        self.assertEqual(report['resource_baseline'], [42, 1, 0])
        self.assertEqual(len(report['checks']), 5)
        self.assertEqual(report['image_sha256'], runner.sha(self.system / 'xos-install.iso'))
        build, = report['commands']
        self.assertEqual(build[0], '${TARGET_CXX}')
        self.assertEqual(self.build_arguments[0], str(self.compiler))
        self.assertEqual(build[build.index('-T') + 1], '${SYSTEM}/sdk/user.ld')
        self.assertIn('${SOURCE}/tests/fixtures/foundation_memory/vma_capacity_guest.cpp', build)
        self.assertEqual(build[-1], '${OUTPUT}/vma_capacity.elf')
        self.assertEqual(self.build_arguments[-1], str(self.output / 'vma_capacity.elf'))
        qemu = report['qemu_command']
        self.assertEqual(qemu[0], '${QEMU}')
        self.assertEqual(self.guest.command[0], str(self.qemu))
        self.assertEqual(qemu[qemu.index('-cdrom') + 1], '${SYSTEM}/xos-install.iso')
        drive = self.guest.command[self.guest.command.index('-drive') + 1]
        self.assertEqual(qemu[qemu.index('-drive') + 1],
                         drive.replace(str(self.disk).replace(',', ',,'), '${WORK_DISK}'))

    def test_compile_failure_also_has_portable_command(self):
        report = self.receipt(compile_failed=True)
        self.assertEqual(report['status'], 'failed')
        self.assertEqual(report['commands'][0][0], '${TARGET_CXX}')
        self.assertNotIn('qemu_command', report)


if __name__ == '__main__':
    unittest.main()
