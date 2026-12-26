#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise XML and Skia selection with a fresh ICU build and locked Qt headers."""

from pathlib import Path
from types import SimpleNamespace
import sys
import unittest
from unittest.mock import patch

import webkit_icu_input_test as fixture

sys.path.insert(0, str(fixture.webkit))
import target_inputs as inputs
from fontconfig.build_target import verify_archive
from xypm_format import canonical, load_json, sha_file


class target_inputs_tests(unittest.TestCase):
    def setUp(self):
        icu = fixture.icu_input_tests()
        self.addCleanup(icu.doCleanups)
        icu.setUp()
        self.icu = icu
        self.args = SimpleNamespace(sdk_build=icu.build, sdk_profile=icu.profile, icu_target=icu.target)
        self.selected = {'icu_target': icu.load()}
        self.binding = icu.report['profile_binding']
        self.font = icu.build.parent / 'fonts'
        self.headers = self.font / 'prefix/include/freetype2'
        self.headers.mkdir(parents=True)
        header = self.headers / 'ft2build.h'
        header.write_bytes(b'locked header')
        self.library = self.font / 'prefix/lib/libfreetype.a'
        self.library.parent.mkdir()
        self.library.write_bytes(fixture.archive('freetype'))
        qt = load_json(inputs.root / 'src/ports/qt6/source_lock.json')
        self.record = {
            'status': 'target_font_stack_linked',
            'profile_binding': self.binding, 'sdk_manifest_sha256': icu.report['sdk_manifest_sha256'],
            'source_locks': {name: sha_file(inputs.root / name)
                             for name in ('src/ports/qt6/source_lock.json', 'src/ports/webkit/source_lock.json')},
            'qtbase_archive_sha256': qt['sha256'],
            'recipe_sha256': sha_file(inputs.port / 'fonts/build_target.py'),
            'fixture_sha256': sha_file(inputs.root / 'tests/fixtures/webkit/font_stack.cpp'),
            'driver_sha256': sha_file(inputs.port / 'icu/xos-compiler'),
            'target_tools': {k.removeprefix('x86_64-elf-'): v['sha256'] for k, v in icu.tools.items()},
            'artifacts': {p.relative_to(self.font).as_posix(): sha_file(p) for p in (header, self.library)},
            **self.selected,
        }
        self.manifest = self.font / 'manifest.json'
        self.manifest.write_bytes(canonical(self.record))
        self.reference = {**self.record, 'artifacts': dict(self.record['artifacts'])}
        snapshot = inputs.metadata_snapshot

        def reference_or_actual(path, expected=None):
            if path.name == 'target_inputs.json':
                return self.reference, '0' * 64
            return snapshot(path, expected)
        self.enterContext(patch.object(inputs, 'metadata_snapshot', reference_or_actual))

    def validate(self):
        return inputs.font_manifest(self.font, self.binding, self.selected)

    def test_current_sdk_and_icu_reopened_before_publication(self):
        _, bound, selected = inputs.sdk_inputs(self.args, '0' * 64)
        self.assertEqual((bound, selected), (self.binding, self.selected))
        inputs.verify_sdk_inputs(self.args, bound, selected)
        self.icu.header.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'ICU headers'):
            inputs.verify_sdk_inputs(self.args, bound, selected)

    def test_without_icu_target_the_original_sdk_is_mandatory(self):
        self.args.icu_target = None
        with self.assertRaisesRegex(ValueError, 'historical'):
            inputs.sdk_inputs(self.args, '0' * 64)
        _, bound, selected = inputs.sdk_inputs(self.args, self.binding['sdk_tree_sha256'])
        self.assertEqual(selected, {})
        inputs.verify_sdk_inputs(self.args, bound, selected)
        with self.assertRaisesRegex(ValueError, 'metadata digest'):
            inputs.font_manifest(self.font, bound, selected)

    def test_current_font_attestation(self):
        self.assertEqual(self.validate(), sha_file(self.manifest))
        for key in ('status', 'fixture_sha256', 'driver_sha256', 'recipe_sha256', 'source_locks',
                    'qtbase_archive_sha256', 'target_tools', 'sdk_manifest_sha256', 'icu_target'):
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.manifest.write_bytes(canonical({**self.record, key: None}))
                self.validate()

    def test_headers_are_exact_even_with_updated_receipt(self):
        extra = self.headers / 'unexpected.h'
        extra.write_bytes(b'extra header')
        with self.assertRaisesRegex(ValueError, 'headers differ'):
            self.validate()
        self.record['artifacts'][extra.relative_to(self.font).as_posix()] = sha_file(extra)
        self.manifest.write_bytes(canonical(self.record))
        with self.assertRaisesRegex(ValueError, 'header receipt'):
            self.validate()
        extra.unlink()
        extra.symlink_to(self.headers / 'ft2build.h')
        self.manifest.write_bytes(canonical(self.reference))
        with self.assertRaisesRegex(ValueError, 'invalid FreeType'):
            self.validate()

    def test_fontconfig_rejects_nested_dependencies(self):
        library = self.library.with_name('libfontconfig.a')
        base = fixture.archive('fccfg')
        library.write_bytes(base + fixture.archive('fcxml')[8:])
        self.assertEqual(verify_archive(library), 2)
        payload = self.library.read_bytes()
        member = f'{"libfreetype.a/":<16}{0:<12}{0:<6}{0:<6}{"644":<8}{len(payload):<10}`\n'
        library.write_bytes(base + member.encode() + payload)
        with self.assertRaisesRegex(ValueError, 'Fontconfig: libfreetype.a'):
            verify_archive(library)
        library.write_bytes(base + fixture.archive('other', machine=183)[8:])
        with self.assertRaisesRegex(ValueError, 'target mismatch'):
            verify_archive(library)

    def test_library_is_a_bound_elf64_target_archive(self):
        self.library.write_bytes(fixture.archive('other', machine=183))
        with self.assertRaisesRegex(ValueError, 'library differs'):
            self.validate()
        self.record['artifacts']['prefix/lib/libfreetype.a'] = sha_file(self.library)
        self.manifest.write_bytes(canonical(self.record))
        with self.assertRaisesRegex(ValueError, 'target mismatch'):
            self.validate()


if __name__ == '__main__':
    unittest.main()
