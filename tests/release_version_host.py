# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host checks for release identifier validation and interpreter boundaries."""

from pathlib import Path
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from release_version import read_release_version, release_directory


class release_version_cases(unittest.TestCase):
    def read(self, value):
        with tempfile.TemporaryDirectory(prefix='xos_release_version_') as temporary:
            path = Path(temporary) / 'VERSION'
            path.write_bytes(value)
            return read_release_version(path)

    def test_release_identifiers_remain_supported(self):
        self.assertEqual(self.read(b'0.0.2-1103\n'), '0.0.2-1103')
        self.assertEqual(self.read(b'RC_1.alpha-2'), 'RC_1.alpha-2')

    def test_code_path_and_control_syntax_is_rejected(self):
        unsafe = (
            b"x' + __import__('os').system('id') + '\n",
            b'x+operator\n', b'../escape\n', b'/absolute\n', b'back\\slash\n',
            b'two words\n', b'line\nbreak\n', b'control\x01\n', b'..\n', b'.\n', b'\xff\n',
        )
        for value in unsafe:
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, 'invalid VERSION'):
                self.read(value)

    def test_release_directory_rejects_symlink_escape(self):
        with tempfile.TemporaryDirectory(prefix='xos_release_root_') as temporary:
            root = Path(temporary) / 'repository'
            releases = root / 'build/releases'
            outside = Path(temporary) / 'outside'
            releases.mkdir(parents=True)
            outside.mkdir()
            self.assertEqual(release_directory(root, 'RC_1.alpha-2'),
                             (releases / 'RC_1.alpha-2').resolve())
            (releases / '0.0.2-1103').symlink_to(outside, target_is_directory=True)
            with self.assertRaisesRegex(ValueError, 'escapes build/releases'):
                release_directory(root, '0.0.2-1103')

    def test_direct_consumers_share_validation(self):
        for relative in ('scripts/package_release.py', 'scripts/package_release_materials.py',
                         'scripts/release_smoke.py'):
            with self.subTest(relative=relative):
                source = (ROOT / relative).read_text()
                self.assertIn('read_release_version', source)
                self.assertNotIn("(ROOT/'VERSION').read_text().strip()", source)

    def test_report_paths_are_python_arguments(self):
        source = (ROOT / 'scripts/release_pipeline.sh').read_text()
        self.assertIn('V="$("$PYTHON" scripts/release_version.py)"', source)
        self.assertEqual(source.count('open(sys.argv[1])'), 2)
        self.assertNotIn("open('$R/package_smoke_report.json')", source)


if __name__ == '__main__':
    unittest.main()
