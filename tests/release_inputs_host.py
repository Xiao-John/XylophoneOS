#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Host regressions for confined historical release notice admission."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import package_release
import package_glibc_sdk
import release_inputs


class release_input_cases(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos_release_inputs_')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.source = self.root / 'source'
        self.destination = self.root / 'destination'
        self.source.mkdir()
        self.destination.mkdir()

    def test_manifest_paths_must_be_canonical_and_relative(self):
        invalid = ('', '.', '..', '../secret', 'a/../secret', '/absolute', 'a\\secret',
                   'a//secret', 'a/./secret', 'a/secret/', 'a\nsecret')
        for value in invalid:
            with self.subTest(value=value), self.assertRaises(release_inputs.UnsafeReleaseInput):
                release_inputs.canonical_relative(value)

    def license_fixture(self):
        (self.source / 'LICENSE').write_text('project license\n')
        (self.source / 'NOTICE').write_text('project notice\n')
        (self.source / 'licenses/modern').mkdir(parents=True)
        (self.source / 'licenses/modern/LICENSE').write_text('nested license\n')
        (self.source / 'src/third_party/newlib').mkdir(parents=True)
        (self.source / 'src/third_party/newlib/COPYING.NEWLIB').write_text('newlib terms\n')
        (self.source / 'vendor').mkdir()
        (self.source / 'vendor/NOTICE').write_text('vendor terms\n')
        components = {'components': [{'name': 'fixture', 'notices': ['vendor/NOTICE']}]}
        (self.source / 'licenses/components.json').write_text(json.dumps(components))

    def test_package_notices_preserve_expected_layout(self):
        self.license_fixture()
        (self.destination / 'LICENSE').write_text('frozen SDK copy\n')
        (self.destination / 'licenses/modern').mkdir(parents=True)
        (self.destination / 'licenses/modern/LICENSE').write_text('frozen nested copy\n')
        with mock.patch.object(package_release, 'ROOT', self.source):
            package_release.copy_notices(self.destination)
        expected = {
            'LICENSE': 'project license\n',
            'NOTICE': 'project notice\n',
            'COPYING.NEWLIB': 'newlib terms\n',
            'licenses/modern/LICENSE': 'nested license\n',
            'third_party_notices/vendor/NOTICE': 'vendor terms\n',
        }
        for relative, content in expected.items():
            with self.subTest(relative=relative):
                self.assertEqual((self.destination / relative).read_text(), content)

    def test_glibc_kit_carries_and_binds_project_materials(self):
        self.license_fixture()
        for name in package_glibc_sdk.XOS_LICENSE_MATERIALS[2:]:
            (self.source / name).write_text(name + "\n")
        (self.source / 'scripts').mkdir()
        for name in package_glibc_sdk.APP_TOOLS:
            (self.source / 'scripts' / name).write_text(name)
        build = self.root / 'build'
        (build / 'sysroot').mkdir(parents=True)
        (build / 'manifest.json').write_text('{}')
        profile = self.root / 'profile.json'
        profile.write_text('{}')
        import hashlib
        digest = hashlib.sha256(profile.read_bytes()).hexdigest()
        metadata = {'sdk_binding': {'source_authentication': {'verification_files': []}, 'cxx_runtime': None}}
        output = self.root / 'kit'
        with mock.patch.object(package_glibc_sdk, 'ROOT', self.source), \
             mock.patch.object(package_glibc_sdk, 'metadata_snapshot', return_value=(metadata, digest)), \
             mock.patch.object(package_glibc_sdk, 'verify_profile', return_value={}):
            result = package_glibc_sdk.package_sdk(build, profile, output)
            for name in package_glibc_sdk.XOS_LICENSE_MATERIALS:
                self.assertEqual((output / name).read_bytes(), (self.source / name).read_bytes())
            self.assertEqual(result['kit_tree_sha256'], package_glibc_sdk.tree_receipt(output)[0])
            (output / 'LICENSE').write_text('tampered')
            self.assertNotEqual(result['kit_tree_sha256'], package_glibc_sdk.tree_receipt(output)[0])
            (self.source / 'licenses/mitnc_exceptions.json').unlink()
            with self.assertRaises(release_inputs.UnsafeReleaseInput):
                package_glibc_sdk.package_sdk(build, profile, self.root / 'missing-kit')
            self.assertFalse((self.root / 'missing-kit').exists())

    def test_final_and_intermediate_links_are_rejected(self):
        outside = self.root / 'outside'
        outside.mkdir()
        (outside / 'secret').write_text('host secret')
        (self.source / 'final-link').symlink_to(outside / 'secret')
        (self.source / 'directory-link').symlink_to(outside, target_is_directory=True)
        for relative in ('final-link', 'directory-link/secret'):
            with self.subTest(relative=relative), self.assertRaises(release_inputs.UnsafeReleaseInput):
                release_inputs.copy_regular(self.source, relative, self.destination, 'copy')
        self.assertFalse((self.destination / 'copy').exists())

    def test_tree_links_and_special_files_are_rejected(self):
        licenses = self.source / 'licenses'
        licenses.mkdir()
        (self.root / 'secret').write_text('host secret')
        (licenses / 'linked-file').symlink_to(self.root / 'secret')
        with self.assertRaises(release_inputs.UnsafeReleaseInput):
            release_inputs.copy_tree(self.source, 'licenses', self.destination)
        (licenses / 'linked-file').unlink()
        (licenses / 'linked-directory').symlink_to(self.root, target_is_directory=True)
        with self.assertRaises(release_inputs.UnsafeReleaseInput):
            release_inputs.copy_tree(self.source, 'licenses', self.destination)
        (licenses / 'linked-directory').unlink()
        os.mkfifo(licenses / 'pipe')
        with self.assertRaises(release_inputs.UnsafeReleaseInput):
            release_inputs.copy_tree(self.source, 'licenses', self.destination)

    def test_destination_links_cannot_escape_staging(self):
        (self.source / 'notice').write_text('safe notice')
        outside = self.root / 'outside'
        outside.mkdir()
        (self.destination / 'escape').symlink_to(outside, target_is_directory=True)
        with self.assertRaises(release_inputs.UnsafeReleaseInput):
            release_inputs.copy_regular(self.source, 'notice', self.destination, 'escape/notice')
        self.assertFalse((outside / 'notice').exists())
        with self.assertRaises(release_inputs.UnsafeReleaseInput):
            release_inputs.copy_regular(self.source, 'notice', self.destination, '')

    def test_source_replacement_aborts_before_publication(self):
        source = self.source / 'notice'
        source.write_text('admitted notice')
        original = release_inputs._copy_data

        def replace_after_copy(source_descriptor, destination_descriptor, size, label):
            digest = original(source_descriptor, destination_descriptor, size, label)
            source.unlink()
            source.write_text('replacement notice')
            return digest

        with mock.patch.object(release_inputs, '_copy_data', side_effect=replace_after_copy):
            with self.assertRaisesRegex(release_inputs.UnsafeReleaseInput, 'changed during admission'):
                release_inputs.copy_regular(self.source, 'notice', self.destination, 'notice')
        self.assertFalse((self.destination / 'notice').exists())

    def test_component_notice_paths_share_validation(self):
        licenses = self.source / 'licenses'
        licenses.mkdir()
        for value in ('../secret', '/absolute', 'a\\secret', 'a//secret', 'a/./secret'):
            (licenses / 'components.json').write_text(json.dumps({
                'components': [{'name': 'fixture', 'notices': [value]}],
            }))
            with self.subTest(value=value), self.assertRaises(release_inputs.UnsafeReleaseInput):
                release_inputs.load_components(self.source)


if __name__ == '__main__':
    unittest.main(verbosity=2)
