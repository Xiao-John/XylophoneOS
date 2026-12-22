#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check native ICU input binding with tiny GNU archives and a synthetic SDK."""

from contextlib import redirect_stderr
from hashlib import sha256
import importlib.util
import io
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

webkit = Path(__file__).resolve().parents[1] / 'src/ports/webkit'
spec = importlib.util.spec_from_file_location('font_builder', webkit / 'fonts/build_target.py')
fonts = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fonts)
import icu_target as icu
import xypm_sdk_profile as sdk
from xypm_format import canonical, load_json, sha_file


def archive(name, machine=62):
    # The admission check reads only the relocatable ELF header of each member.
    payload = struct.pack('<16sHHI40x', b'\x7fELF\x02\x01\x01', 1, machine, 1)
    member = f'{name + ".o/":<16}{0:<12}{0:<6}{0:<6}{"644":<8}{len(payload):<10}`\n'
    return b'!<arch>\n' + member.encode() + payload


class icu_input_tests(unittest.TestCase):
    def setUp(self):
        work = Path(self.enterContext(TemporaryDirectory())).resolve()
        self.target = work / 'icu'
        self.manifest = self.target / 'manifest.json'
        self.prefix = self.target / 'install'
        self.include = self.prefix / 'include'
        (self.include / 'unicode').mkdir(parents=True)
        self.header = self.include / 'unicode/utypes.h'
        self.header.write_bytes(b'example utypes')
        (self.include / 'unicode/udat.h').write_bytes(b'example udat')
        (self.prefix / 'lib').mkdir()
        for name in ('data', 'i18n', 'uc'):
            (self.prefix / f'lib/libicu{name}.a').write_bytes(archive(name))

        # Use a small public tree and a separate source lock. Keep production
        # recipe and header hashing, strict JSON, SDK tree and profile checks.
        recipe = work / 'recipe'
        recipe.mkdir()
        for name in ('build_target.py', 'prepare_target.py', 'icu_target.py', 'xos-compiler'):
            (recipe / name).write_text(name)
        lock = load_json(icu.port / 'source_lock.json')
        headers = {p.relative_to(self.include).as_posix(): sha_file(p) for p in self.include.glob('unicode/*.h')}
        lock.update(headers_sha256=sha256(canonical(headers)).hexdigest(), header_count=len(headers))
        (recipe / 'source_lock.json').write_bytes(canonical(lock))
        self.enterContext(patch.object(icu, 'port', recipe))

        self.build = work / 'sdk'
        self.profile = work / 'profile.json'
        (self.build / 'sysroot').mkdir(parents=True)
        (self.build / 'sysroot/header.h').write_bytes(b'sdk')
        self.tools = {'x86_64-elf-' + name: {'available': True, 'version_exit_code': 0,
                                            'sha256': sha256(name.encode()).hexdigest()}
                      for name in ('as', 'ld', 'ar', 'ranlib', 'gcc', 'g++')}
        (self.build / 'manifest.json').write_bytes(canonical({
            'profile': 'xos_glibc_static_research_v1', 'tools': self.tools}))
        self.enterContext(patch.object(icu, 'tool_identity', self.tools.__getitem__))
        self.enterContext(patch.object(sdk, 'glibc_binding', side_effect=lambda *args: {
            'runtime_model': 'test', 'source_authentication': {}, 'cxx_runtime': {'include_directories': []}}))
        profile = sdk.profile_fields('glibc', 'xos-x86_64-glibc-icu-test',
                                     sdk.inspect_sdk('glibc', self.build, cxx=True))
        self.profile.write_bytes(canonical(profile))
        inputs, _, _ = icu.build_inputs(self.build, self.profile)
        self.report = icu.installed_receipt(self.target, inputs)
        self.manifest.write_bytes(canonical(self.report))
        self.cli = ['--output', str(work / 'fonts'), '--sdk-build', str(self.build),
                    '--sdk-profile', str(self.profile), '--qtbase-archive', str(work / 'qt.tar.xz')]

    def load(self):
        return icu.load_icu_target(self.target, self.build, self.profile)

    def test_icu_target_and_archive_are_exclusive(self):
        for options in ([], ['--icu-target', 'd', '--icu-archive', 'a']):
            with self.subTest(options=options), redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                fonts.parse_args(self.cli + options)
        args = fonts.parse_args(self.cli + ['--icu-target', str(self.target)])
        _, binding, record = fonts.icu_inputs(args, {'sdk_tree_sha256': '0' * 64})
        self.assertEqual(record, {'icu_target': self.load()})
        self.assertEqual(binding, self.report['profile_binding'])
        self.assertEqual(record['icu_target']['manifest_sha256'], sha_file(self.manifest))
        icu.verify_icu_target(self.target, self.build, self.profile, record['icu_target'])

    def test_archive_still_requires_its_original_sdk_and_digest(self):
        package = self.target / 'package.tar.zst'
        package.write_bytes(b'archive')
        args = fonts.parse_args(self.cli + ['--icu-archive', str(package)])
        lock = dict(archive_sha256=sha_file(package), sdk_tree_sha256='0' * 64)
        with self.assertRaisesRegex(ValueError, 'SDK'):
            fonts.icu_inputs(args, lock)
        lock['sdk_tree_sha256'] = self.report['sdk_tree_sha256']
        self.assertEqual(fonts.icu_inputs(args, lock)[2], {'icu_archive_sha256': sha_file(package)})
        package.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'digest'):
            fonts.icu_inputs(args, lock)

    def test_only_the_complete_recomputed_receipt_is_accepted(self):
        for key in self.report:
            with self.subTest(key=key):
                self.manifest.write_bytes(canonical({**self.report, key: None}))
                with self.assertRaisesRegex(ValueError, 'ICU target'):
                    self.load()
        self.manifest.write_bytes(b'{"status":"static_icu_built","status":"static_icu_built"}')
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            self.load()

    def test_header_content_is_pinned_even_if_the_receipt_is_rewritten(self):
        self.header.write_bytes(b'changed')
        self.report['headers_sha256'] = sha256(canonical({
            p.relative_to(self.include).as_posix(): sha_file(p) for p in self.include.glob('unicode/*.h')
        })).hexdigest()
        self.manifest.write_bytes(canonical(self.report))
        with self.assertRaisesRegex(ValueError, 'headers'):
            self.load()

    def test_extra_missing_and_redirected_headers(self):
        stale = self.include / 'unexpected.h'
        stale.touch()
        with self.assertRaisesRegex(ValueError, 'headers'):
            self.load()
        stale.unlink()
        self.header.unlink()
        with self.assertRaisesRegex(ValueError, 'headers'):
            self.load()
        self.header.symlink_to(self.include / 'unicode/udat.h')
        with self.assertRaisesRegex(ValueError, 'include entry'):
            self.load()

    def test_all_three_archives_are_mandatory_and_checked_as_target_objects(self):
        for name in self.report['artifacts']:
            with self.subTest(name=name):
                path = self.prefix / name
                data = path.read_bytes()
                path.unlink()
                with self.assertRaises(ValueError):
                    self.load()
                path.write_bytes(archive('foreign', machine=183))
                with self.assertRaisesRegex(ValueError, 'target mismatch'):
                    self.load()
                path.write_bytes(data)

    def test_manifest_cannot_redirect_or_omit_a_library(self):
        name = 'lib/libicudata.a'
        expected = self.report['artifacts'].pop(name)
        for extra in ({}, {'../other/libicudata.a': expected}):
            self.manifest.write_bytes(canonical({
                **self.report, 'artifacts': {**self.report['artifacts'], **extra}}))
            with self.assertRaisesRegex(ValueError, 'ICU target'):
                self.load()
        self.report['artifacts'][name] = expected
        self.manifest.write_bytes(canonical(self.report))
        library = self.prefix / name
        moved = library.rename(self.target / 'moved.a')
        library.symlink_to(moved)
        with self.assertRaisesRegex(ValueError, 'symlink'):
            self.load()

    def test_archive_replaced_with_a_new_receipt_during_build(self):
        before = self.load()
        name = 'lib/libicuuc.a'
        (self.prefix / name).write_bytes(archive('updated'))
        with self.assertRaisesRegex(ValueError, 'ICU target'):
            self.load()
        self.report['artifacts'][name] = sha_file(self.prefix / name)
        self.manifest.write_bytes(canonical(self.report))
        with self.assertRaisesRegex(ValueError, 'changed during'):
            icu.verify_icu_target(self.target, self.build, self.profile, before)

    def test_abi_tool_identity_and_real_tree_are_checked(self):
        self.tools['x86_64-elf-as']['available'] = False
        with self.assertRaisesRegex(ValueError, 'x86_64-elf-as'):
            self.load()
        self.tools['x86_64-elf-as']['available'] = True
        (self.build / 'sysroot/header.h').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'SDK binding'):
            self.load()

    def test_recipe_profile_file_and_source_lock_drift(self):
        for path in (icu.port / 'build_target.py', icu.port / 'xos-compiler',
                     icu.port / 'source_lock.json', self.profile):
            with self.subTest(name=path.name):
                original = path.read_bytes()
                path.write_bytes(original + b'\n')
                with self.assertRaisesRegex(ValueError, 'ICU target'):
                    self.load()
                path.write_bytes(original)


if __name__ == '__main__':
    unittest.main()
