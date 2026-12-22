# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host-only checks for source licensing and exception boundaries."""
import json
import hashlib
from unittest.mock import patch
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from license_policy import check_source, load_policy
from license_audit import required_notices, verify_source_snapshot, legacy_changed


class LicensePolicyTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root / 'licenses').mkdir()
        (self.root / 'notice').write_text('notice')
        (self.root / 'src/ports/glibc').mkdir(parents=True)
        (self.root / 'src/ports/a.patch').write_text('diff')
        self.entry = {'prefix': 'src/ports/glibc/', 'license': 'Apache-2.0',
                      'reason': 'compatible', 'upstream_notice': 'notice',
                      'purpose': 'preserve_compatible_license'}

    def policy(self, entries):
        (self.root / 'licenses/mitnc_exceptions.json').write_text(json.dumps({'version': 1, 'exceptions': entries}))
        return load_policy(self.root)

    def test_paths_rejected(self):
        for path in ('../bad/', '/src/ports/', 'src/../ports/', 'src/', 'src/ports', 'src//ports/'):
            with self.subTest(path=path), self.assertRaises(ValueError):
                self.policy([{**self.entry, 'prefix': path}])
        with self.assertRaises(ValueError):
            self.policy([self.entry, self.entry])
        with self.assertRaises(ValueError):
            self.policy([{**self.entry, 'upstream_notice': '../notice'}])

    def test_directory_boundary_and_legacy_apache(self):
        policy = self.policy([self.entry])
        apache = '// SPDX-License-Identifier: Apache-2.0\n'
        self.assertIsNone(check_source('src/ports/glibc/a.c', apache, policy, {}, set(), set()))
        self.assertIsNotNone(check_source('src/ports/glibc_extra/a.c', apache, policy, {}, set(), set()))
        self.assertIsNotNone(check_source('src/other/a.c', apache, policy, {}, set(), set()))
        self.assertIsNotNone(check_source('src/ports/glibc/a.c', '# no license', policy, {}, set(), set()))

    def test_compatible_historical_expressions(self):
        for expression in ('MIT', 'MIT AND Apache-2.0', 'Apache-2.0', 'LicenseRef-newlib-wcwidth'):
            with self.subTest(expression=expression):
                policy = self.policy([{**self.entry, 'license': expression}])
                self.assertIsNone(check_source('src/ports/glibc/a.c',
                    '// SPDX-License-Identifier: ' + expression + '\n', policy, {}, set(), set()))
                self.assertIsNotNone(check_source('src/ports/glibc/a.c',
                    '// SPDX-License-Identifier: LicenseRef-MITNC-1.0\n', policy, {}, set(), set()))
        with self.assertRaises(ValueError):
            self.policy([{**self.entry, 'license': 'MIT OR Apache-2.0'}])

    def test_preserve_patch_and_component(self):
        entry = {**self.entry, 'license': 'preserve-per-file', 'purpose': 'preserve_upstream'}
        del entry['prefix']
        entry['path'] = 'src/ports/a.patch'
        policy = self.policy([entry])
        self.assertIsNone(check_source(entry['path'], 'diff --git a b', policy, {}, set(), set()))
        self.assertIsNone(check_source('src/a.c', '// SPDX-License-Identifier: MIT\n', policy, {'src/a.c': 'MIT'}, set(), set()))
        self.assertIsNotNone(check_source('src/a.c', '// SPDX-License-Identifier: Apache-2.0\n', policy, {'src/a.c': 'MIT'}, set(), set()))

    def test_legacy_needs_new_contributions_identified(self):
        path = 'src/a.c'
        self.assertIsNone(check_source(path, 'old', [], {}, {path}, set()))
        self.assertIsNotNone(check_source(path, 'modified', [], {}, {path}, {path}))
        self.assertIsNotNone(check_source(path, '// SPDX-License-Identifier: LicenseRef-MITNC-1.0\n', [], {}, {path}, {path}))
        self.assertIsNone(check_source(path, '// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0\n', [], {}, {path}, {path}))

    def test_json_and_exception_validation(self):
        path = self.root / 'licenses/mitnc_exceptions.json'
        path.write_text('{"version": 1, "version": 1, "exceptions": []}')
        with self.assertRaises(ValueError):
            load_policy(self.root)
        path.write_text('{"version": true, "exceptions": []}')
        with self.assertRaises(ValueError):
            load_policy(self.root)
        with self.assertRaises(ValueError):
            self.policy([{**self.entry, 'prefix': 'src/ports/absent/'}])
        with self.assertRaises(ValueError):
            self.policy([{**self.entry, 'prefix': 'src/ports/glibc/\n'}])
        (self.root / 'src/ports/glibc/a.c').write_text('')
        overlap = {**self.entry, 'path': 'src/ports/glibc/a.c'}
        del overlap['prefix']
        with self.assertRaises(ValueError):
            self.policy([self.entry, overlap])
        preserve = {**overlap, 'license': 'preserve-per-file', 'purpose': 'preserve_upstream'}
        with self.assertRaises(ValueError):
            self.policy([preserve])

    def test_spdx_must_be_leading_comment(self):
        name = 'src/a.py'
        tag = '# SPDX-License-Identifier: LicenseRef-MITNC-1.0'
        self.assertIsNone(check_source(name, '#!/usr/bin/python3\n' + tag, [], {}, set(), set()))
        self.assertIsNotNone(check_source(name, 'value = "' + tag + '"', [], {}, set(), set()))
        self.assertIsNotNone(check_source(name, 'value = 1\n' + tag, [], {}, set(), set()))
        self.assertIsNotNone(check_source(name, '\n' * 12 + tag, [], {}, set(), set()))

    def test_legacy_baseline_without_git(self):
        source = self.root / 'source.c'
        source.write_text('historical source')
        digest = hashlib.sha256(b'historical source').hexdigest()
        baseline = {'files': ['source.c'], 'source_sha256': {'source.c': digest}}
        self.assertFalse(legacy_changed(self.root, 'source.c', baseline))
        source.write_text('changed source')
        self.assertTrue(legacy_changed(self.root, 'source.c', baseline))
        with self.assertRaisesRegex(ValueError, 'baseline hash missing'):
            legacy_changed(self.root, 'source.c', {'files': ['source.c']})
        with self.assertRaisesRegex(ValueError, 'invalid legacy'):
            legacy_changed(self.root, 'source.c', {'source_sha256': {'source.c': 'bad'}})

    def test_build_snapshot_hash(self):
        (self.root / 'source.c').write_text('old build source')
        digest = hashlib.sha256(b'old build source').hexdigest()
        with patch('license_audit.ROOT', self.root):
            verify_source_snapshot({'source.c': digest})
            (self.root / 'source.c').write_text('changed source')
            with self.assertRaises(ValueError):
                verify_source_snapshot({'source.c': digest})
            with self.assertRaises(ValueError):
                verify_source_snapshot({})

    def test_required_sdk_materials(self):
        files = {p: 'digest' for p in ('LICENSE', 'NOTICE', 'licenses/mit_legacy.txt', 'licenses/legacy_mit_files.json', 'licenses/apache_2_0_legacy.txt', 'licenses/mitnc_exceptions.json', 'licenses/fatfs.txt', 'licenses/newlib.txt', 'licenses/components.json')}
        required_notices(files)
        for path in ('licenses/apache_2_0_legacy.txt', 'licenses/mitnc_exceptions.json'):
            with self.subTest(path=path), self.assertRaises(SystemExit):
                required_notices({k: v for k, v in files.items() if k != path})


if __name__ == '__main__':
    unittest.main()
