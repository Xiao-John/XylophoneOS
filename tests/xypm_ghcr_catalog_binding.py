# SPDX-License-Identifier: Apache-2.0
"""Host checks for the real system catalog snapshot and artifact admission."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from build import bind_xypm_catalog_artifact, capture_xypm_catalog
from xypm_format import PackageError
from xypm_ghcr_catalog import header, load_catalog


class catalog_binding_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos-catalog-binding-')
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.source = self.directory / 'catalog.json'
        self.build = self.directory / 'system'
        self.build.mkdir()
        self.catalog = {'registry_ip': '192.0.2.1', 'blob_ip': '192.0.2.2',
                        'ca_generation': 7, 'ca_sha256': 'a' * 64,
                        'packages': {'zstd': {'repository': 'owner/xypm-zstd',
                                             'channel': 'stable-glibc-four-ports-v1'}}}
        self.original = (json.dumps(self.catalog, indent=4) + '\n\n').encode()
        self.source.write_bytes(self.original)

    def capture_and_emit(self):
        binding = capture_xypm_catalog(self.source)
        target = self.build / binding['xypm_ghcr_catalog_header']
        target.write_bytes(header(binding['xypm_ghcr_catalog']).encode('utf-8'))
        return binding, target

    def test_validated_value_original_bytes_and_actual_header_are_bound(self):
        binding, target = self.capture_and_emit()
        artifacts = bind_xypm_catalog_artifact(self.source, binding, self.build)
        self.assertEqual(binding['xypm_ghcr_catalog'], self.catalog)
        self.assertEqual(binding['xypm_ghcr_catalog_sha256'], hashlib.sha256(self.original).hexdigest())
        self.assertEqual(artifacts, {target.name: {'bytes': target.stat().st_size,
                                                'sha256': hashlib.sha256(target.read_bytes()).hexdigest()}})

    def test_fixed_pin_catalog_uses_the_same_binding(self):
        self.catalog['packages']['zstd'] = {'repository': 'owner/xypm-zstd',
                                          'manifest_sha256': 'b' * 64, 'xpk_sha256': 'c' * 64}
        self.source.write_text(json.dumps(self.catalog))
        binding, _ = self.capture_and_emit()
        self.assertEqual(binding['xypm_ghcr_catalog'], self.catalog)
        self.assertEqual(len(bind_xypm_catalog_artifact(self.source, binding, self.build)), 1)

    def test_duplicate_keys_are_rejected_by_the_strict_parser(self):
        self.source.write_bytes(b'{"registry_ip":"192.0.2.1",' + self.original[1:])
        with self.assertRaises(PackageError):
            capture_xypm_catalog(self.source)

    def test_schema_invalid_channel_is_rejected(self):
        self.catalog['packages']['zstd']['channel'] = 'unapproved-channel'
        self.source.write_text(json.dumps(self.catalog))
        with self.assertRaises(PackageError):
            capture_xypm_catalog(self.source)

    def test_source_change_during_snapshot_validation_is_rejected(self):
        def change_original(snapshot):
            self.assertNotEqual(snapshot, self.source)
            self.assertEqual(snapshot.read_bytes(), self.original)
            self.source.write_bytes(self.original + b' ')
            return load_catalog(snapshot)
        with patch('xypm_ghcr_catalog.load_catalog', side_effect=change_original):
            with self.assertRaisesRegex(ValueError, 'changed during capture'):
                capture_xypm_catalog(self.source)

    def test_semantically_identical_source_rewrite_is_rejected(self):
        binding, _ = self.capture_and_emit()
        self.source.write_text(json.dumps(self.catalog))
        with self.assertRaisesRegex(ValueError, 'changed during build'):
            bind_xypm_catalog_artifact(self.source, binding, self.build)

    def test_generated_header_change_is_rejected(self):
        binding, target = self.capture_and_emit()
        target.write_bytes(target.read_bytes() + b'// changed\n')
        with self.assertRaisesRegex(ValueError, 'header changed'):
            bind_xypm_catalog_artifact(self.source, binding, self.build)

    def test_missing_generated_header_is_rejected(self):
        binding, target = self.capture_and_emit()
        target.unlink()
        with self.assertRaises(FileNotFoundError):
            bind_xypm_catalog_artifact(self.source, binding, self.build)

    def test_default_catalog_is_explicitly_absent(self):
        (self.build / 'xypm_ghcr_catalog.hpp').write_bytes(b'unused stale output')
        binding = capture_xypm_catalog(None)
        self.assertEqual(binding, {'xypm_ghcr_catalog': None, 'xypm_ghcr_catalog_sha256': None,
                                   'xypm_ghcr_catalog_header': None})
        self.assertEqual(bind_xypm_catalog_artifact(None, binding, self.build), {})


if __name__ == '__main__':
    unittest.main()
