#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Candidate identity and guest evidence failure regressions; never starts QEMU."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from build_candidate import validate_install_identity
from install_dash import project_root
import foundation_boot_guest as boot
import virtio_block_guest as block
from report_manifest_check import check_reports


class DeliveryChecks(unittest.TestCase):
    def assert_flat(self, output, status):
        checked = check_reports(output.parent)
        self.assertEqual(checked['status'], 'passed', checked)
        report = json.loads((output / 'report.json').read_text())
        self.assertEqual(report['status'], status)
        self.assertNotIn('sha256', json.dumps(report))
        manifest = json.loads((output / 'manifest.json').read_text())
        self.assertEqual(set(manifest['files']),
                         {path.relative_to(output).as_posix() for path in output.rglob('*')
                          if path.is_file() and path.name != 'manifest.json'})
        return report, manifest

    def test_new_elf_and_historical_raw_identity(self):
        modern = {'build_id': 'current', 'boot_kernel': 'kernel_boot.elf',
                  'artifacts': {'kernel.bin': {'sha256': 'raw'},
                                'kernel_boot.elf': {'sha256': 'elf'}}}
        validate_install_identity(modern, {'build_id': 'current', 'kernel_sha256': 'elf'})
        sealed = dict(modern, storage_backend={'backend': 'virtio_blk_modern', 'pci_instance': 49})
        matching = {'build_id': 'current', 'kernel_sha256': 'elf', 'storage_backend': sealed['storage_backend']}
        validate_install_identity(sealed, matching)
        with self.assertRaises(ValueError):
            validate_install_identity(sealed, dict(matching, storage_backend={'backend': 'ata_primary_master'}))
        historical = {'build_id': 'old', 'artifacts': {'kernel.bin': {'sha256': 'raw'}}}
        validate_install_identity(historical, {'build_id': 'old', 'kernel_sha256': 'raw'})
        for install in ({'build_id': 'current', 'kernel_sha256': 'raw'},
                        {'build_id': 'old', 'kernel_sha256': 'elf'},
                        {'build_id': 'current', 'kernel_sha256': 'changed'}):
            with self.subTest(install=install), self.assertRaises(ValueError):
                validate_install_identity(modern, install)
        with self.assertRaises(ValueError):
            validate_install_identity(historical, {'build_id': 'old', 'kernel_sha256': 'changed'})

    def test_flat_success_and_failure_membership(self):
        for runner in (boot, block):
            for status in ('passed', 'failed'):
                with self.subTest(runner=runner.__name__, status=status), tempfile.TemporaryDirectory() as temporary:
                    output = Path(temporary) / 'run'
                    output.mkdir()
                    (output / 'serial.log').write_bytes(b'original serial bytes\r\n')
                    (output / 'probe.elf').write_bytes(b'fixture ELF bytes')
                    bindings = {'system': {'iso_sha256': 'a' * 64}}
                    runner.write_evidence(output, {'status': status, 'probe_file': 'probe.elf'}, bindings)
                    _, manifest = self.assert_flat(output, status)
                    self.assertEqual(manifest['external_bindings'], bindings)
                    self.assertNotIn('manifest.json', manifest['files'])
                    (output / 'probe.elf').write_bytes(b'changed after sealing')
                    self.assertEqual(check_reports(output.parent)['status'], 'failed')

    def test_both_runners_preserve_preflight_failure(self):
        for runner in (boot, block):
            with self.subTest(runner=runner.__name__), tempfile.TemporaryDirectory() as temporary:
                output = Path(temporary) / 'run'
                argv = [runner.__name__, '--system', str(Path(temporary) / 'missing'), '--output', str(output)]
                with patch.object(sys, 'argv', argv), patch.object(runner, 'verify_system',
                        side_effect=ValueError('source binding rejected')), patch.object(runner, 'Guest') as guest:
                    with self.assertRaisesRegex(ValueError, 'source binding rejected'):
                        runner.main()
                    guest.assert_not_called()
                report, _ = self.assert_flat(output, 'failed')
                self.assertEqual(report['error'], 'source binding rejected')

    def test_boot_builder_metadata_stays_outside_evidence(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            system = folder / 'system'
            reports = folder / 'reports'
            system.mkdir()
            reports.mkdir()
            output = reports / 'run'
            (system / 'kernel_boot.elf').write_bytes(b'kernel fixture')
            (system / 'user_hello.elf').write_bytes(b'payload fixture')
            metadata = {'build_id': 'test', 'boot_kernel': 'kernel_boot.elf',
                        'boot_kernel_iso_name': 'KERNEL.ELF', 'capacity_probe': True,
                        'artifacts': {'kernel_boot.elf': {'sha256': boot.sha(system / 'kernel_boot.elf')}}}
            (system / 'manifest.json').write_text(json.dumps(metadata))

            def failed_builder(arguments, **_):
                payload = Path(arguments[arguments.index('--dash-manifest') + 1])
                installer = Path(arguments[arguments.index('--manifest') + 1])
                self.assertFalse(payload.is_relative_to(output))
                self.assertFalse(installer.is_relative_to(output))
                self.assertTrue(payload.is_relative_to(ROOT / 'build'))
                self.assertEqual(project_root(payload), ROOT)
                record = json.loads(payload.read_text())
                self.assertEqual(record['sha256'], boot.sha(Path(record['elf'])))
                raise RuntimeError('installer builder rejected fixture')

            argv = ['boot', '--system', str(system), '--output', str(output)]
            symbols = '0000000000100000 T kernel_start\n0000000000200000 T kernel_end\n'
            with patch.object(sys, 'argv', argv), patch.object(boot, 'verify_system', return_value={'build_id': 'test'}), \
                    patch.object(boot.subprocess, 'check_output', return_value=symbols), \
                    patch.object(boot.subprocess, 'run', side_effect=failed_builder), patch.object(boot, 'Guest') as guest:
                with self.assertRaisesRegex(RuntimeError, 'installer builder rejected fixture'):
                    boot.main()
                guest.assert_not_called()
            report, manifest = self.assert_flat(output, 'failed')
            self.assertEqual(report['error'], 'installer builder rejected fixture')
            self.assertIn('large_payload.elf', manifest['files'])
            self.assertIn('install_build.log', manifest['files'])
            self.assertFalse((output / 'payload_manifest.json').exists())
            self.assertFalse((output / 'install_manifest.json').exists())

    def test_real_builder_rejects_manifest_outside_project(self):
        with tempfile.TemporaryDirectory() as temporary:
            manifest = Path(temporary) / 'payload_manifest.json'
            manifest.write_text('{}')
            with self.assertRaisesRegex(SystemExit, 'cannot locate project root'):
                project_root(manifest)

    def test_block_guest_and_cleanup_failures_keep_raw_logs(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            system = folder / 'system'
            reports = folder / 'reports'
            system.mkdir()
            reports.mkdir()
            output = reports / 'run'
            (system / 'manifest.json').write_text(json.dumps({'build_id': 'test',
                'storage_backend': {'backend': 'ata_primary_master', 'pci_instance': 0}}))
            executable = folder / 'qemu-test-double'
            executable.write_bytes(b'never executed')

            class FailedGuest:
                def __init__(self, *_args, **_kwargs):
                    self.command = [str(executable)]
                    self.qmp_path = None
                    self.output = b'raw guest failure\r\n'

                def expect(self, *_args, **_kwargs):
                    raise AssertionError('guest failed before prompt')

                def close(self):
                    (output / 'write_serial.log').write_bytes(self.output)
                    raise OSError('cleanup failed after serial save')

            def probe(_sdk, target):
                target.write_bytes(b'probe test double')

            argv = ['block', '--backend', 'ata', '--system', str(system), '--output', str(output)]
            with patch.object(sys, 'argv', argv), patch.object(block, 'verify_system', return_value={'build_id': 'test'}), \
                    patch.object(block, 'build_probe', side_effect=probe), patch.object(block, 'make_image', return_value=b'disk'), \
                    patch.object(block, 'transfer'), patch.object(block, 'Guest', FailedGuest), \
                    patch.object(block.subprocess, 'check_output', return_value='QEMU test double\n'):
                with self.assertRaisesRegex(OSError, 'cleanup failed after serial save'):
                    block.main()
            report, manifest = self.assert_flat(output, 'failed')
            self.assertEqual(report['error'], 'guest failed before prompt')
            self.assertEqual(report['close_error'], 'cleanup failed after serial save')
            self.assertEqual((output / 'write_serial.log').read_bytes(), b'raw guest failure\r\n')
            self.assertIn('block_backend_guest.elf', manifest['files'])
            self.assertIn('write', manifest['external_bindings']['qemu'])


if __name__ == '__main__':
    unittest.main()
