#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host checks for terminal SDK license material admission."""
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import build_glibc_terminal_support
from xos_app import sdk_notices


class TerminalMaterials(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.sdk = Path(self.tmp.name)
        self.root = self.sdk / 'sysroot'
        self.terminal = self.root / 'usr/share/xos/terminal-support'
        for name in ('usr/share/xos-glibc/COPYING.LIB', 'usr/share/xos-glibc/LICENSES'):
            self.write(self.root / name, 'glibc terms')

    def write(self, path, value):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(value)

    def notices(self):
        return dict((name, path.read_bytes()) for path, name in
                    sdk_notices(self.sdk, {'runtime_family': 'glibc'}, 'c'))

    def test_new_materials_are_inputs_and_follow_sdk(self):
        names = ('NOTICE', 'licenses/mit_legacy.txt', 'licenses/legacy_mit_files.json',
                 'licenses/apache_2_0_legacy.txt', 'licenses/mitnc_exceptions.json')
        inputs = set(build_glibc_terminal_support.input_paths())
        self.assertTrue(all(ROOT / name in inputs for name in ('LICENSE', *names)))
        self.write(self.terminal / 'LICENSE', 'SPDX-License-Identifier: LicenseRef-MITNC-1.0\n')
        for name in names:
            self.write(self.terminal / name, name)
        found = self.notices()
        for name in ('LICENSE', *names):
            self.assertIn('usr/share/xos/terminal-support/' + name, found)
        for name in names:
            path = self.terminal / name
            data = path.read_bytes()
            path.unlink()
            with self.subTest(name=name), self.assertRaises(ValueError):
                self.notices()
            path.write_bytes(data)

    def test_legacy_apache_sdk_remains_readable(self):
        self.write(self.terminal / 'LICENSE', 'Apache License, Version 2.0\n')
        self.write(self.terminal / 'licenses/mit_legacy.txt', 'MIT historical terms')
        found = self.notices()
        self.assertIn('usr/share/xos/terminal-support/LICENSE', found)
        self.assertIn('usr/share/xos/terminal-support/licenses/mit_legacy.txt', found)
        self.assertNotIn('usr/share/xos/terminal-support/NOTICE', found)


if __name__ == '__main__':
    unittest.main(verbosity=2)
