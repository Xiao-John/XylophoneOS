#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise WebP mode selection and receipt verification with small host fixtures."""

from hashlib import sha256
import importlib.util
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

builder = Path(__file__).resolve().parents[1] / 'src/ports/webkit/webp/build_target.py'
spec = importlib.util.spec_from_file_location('webp_builder', builder)
webp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(webp)
import mux_target as mux
import xypm_sdk_profile as sdk
from xypm_format import canonical, sha_file


def archive(machine=62):
    member = struct.pack('<16sHHI40x', b'\x7fELF\x02\x01\x01', 1, machine, 1)
    header = f'{"codec.o/":<16}{0:<12}{0:<6}{0:<6}{"644":<8}{len(member):<10}`\n'
    return b'!<arch>\n' + header.encode() + member


class webp_mux_tests(unittest.TestCase):
    def setUp(self):
        self.work = Path(self.enterContext(TemporaryDirectory())).resolve()
        self.sdk = self.work / 'sdk'
        self.profile = self.work / 'profile.json'
        self.target = self.work / 'target'
        self.prefix = self.target / 'prefix'
        self.manifest = self.target / 'manifest.json'
        self.probe = self.target / 'webp_mux.elf'

        (self.sdk / 'sysroot').mkdir(parents=True)
        (self.sdk / 'sysroot/header.h').write_bytes(b'sdk')
        self.tools = {'x86_64-elf-' + name: {
            'available': True, 'version_exit_code': 0, 'path': name, 'sha256': sha256(name.encode()).hexdigest(),
        } for name in ('gcc', 'g++', 'ar', 'ranlib', 'as', 'ld', 'nm')}
        (self.sdk / 'manifest.json').write_bytes(canonical({
            'profile': 'xos_glibc_static_research_v1', 'tools': self.tools}))
        self.enterContext(patch.object(mux, 'tool_identity', self.tools.__getitem__))
        self.enterContext(patch.object(sdk, 'glibc_binding', side_effect=lambda *args: {
            'runtime_model': 'threaded', 'source_authentication': {}, 'cxx_runtime': {'include_directories': []}}))
        inspected = sdk.inspect_sdk('glibc', self.sdk, cxx=True, features={'threads'})
        self.profile.write_bytes(canonical(sdk.profile_fields('glibc', 'xos-x86_64-glibc-webp-test', inspected)))

        self.headers = self.prefix / 'include/webp'
        self.headers.mkdir(parents=True)
        for name in ('mux.h', 'encode.h', 'mux_types.h', 'demux.h', 'decode.h'):
            (self.headers / name).write_text(name)
        header_map = {p.relative_to(self.prefix).as_posix(): sha_file(p) for p in self.headers.iterdir()}
        self.enterContext(patch.dict(mux.header_digests, {True: sha256(canonical(header_map)).hexdigest()}))
        notices = self.prefix / 'share/licenses/libwebp'
        notices.mkdir(parents=True)
        for name in ('COPYING', 'PATENTS'):
            (notices / name).write_bytes((mux.port / (name + '.upstream')).read_bytes())
        (self.prefix / 'lib').mkdir()
        self.libraries = {name: self.prefix / 'lib' / name for name in mux.required_symbols}
        for library in self.libraries.values():
            library.write_bytes(archive())
        self.symbols = {name: set(symbols) for name, symbols in mux.required_symbols.items()}

        def nm(command, *, text):
            self.assertEqual(command[:-1], ['nm', '-g', '--defined-only', '-P'])
            return ''.join(f'{symbol} T 0 1\n' for symbol in self.symbols[command[-1].name])

        self.enterContext(patch.object(mux.subprocess, 'check_output', side_effect=nm))
        header = struct.pack('<16sHHIQQQIHHHHHH', b'\x7fELF\x02\x01\x01', 2, 62, 1, 0, 64, 0, 0, 64, 56, 1, 0, 0, 0)
        self.probe.write_bytes(header + struct.pack('<IIQQQQQQ', 1, 5, 0, 0, 0, 120, 120, 4096))
        inputs, _, _, _ = mux.build_inputs(self.sdk, self.profile, True)
        self.report = {'status': 'static_webp_installed', **inputs, **mux.mux_probe(self.target)}
        self.write_report()

    def write_report(self):
        self.report['files'] = {p.relative_to(self.prefix).as_posix(): sha_file(p)
                                for p in self.prefix.rglob('*') if p.is_file()}
        self.manifest.write_bytes(canonical(self.report))

    def load(self):
        return mux.load_mux_target(self.target, self.sdk, self.profile)

    def test_only_the_mux_library_switch_changes(self):
        off, on = (set(webp.build_options(mode)) for mode in (False, True))
        self.assertEqual(off - on, {'-DWEBP_BUILD_LIBWEBPMUX=OFF'})
        self.assertEqual(on - off, {'-DWEBP_BUILD_LIBWEBPMUX=ON'})
        self.assertTrue({'-DWEBP_BUILD_WEBPMUX=OFF', '-DWEBP_USE_THREAD=ON', '-DBUILD_SHARED_LIBS=OFF'} <= off & on)

    def test_default_installation_and_unexpected_mux_archive(self):
        (self.headers / 'mux.h').unlink()
        headers = {p.relative_to(self.prefix).as_posix(): sha_file(p) for p in self.headers.iterdir()}
        self.enterContext(patch.dict(mux.header_digests, {False: sha256(canonical(headers)).hexdigest()}))
        inputs = {**self.report, 'with_mux': False}
        with self.assertRaisesRegex(ValueError, 'unexpected WebPMux'):
            mux.installed_files(self.prefix, inputs, 'nm')
        self.libraries['libwebpmux.a'].unlink()
        files = mux.installed_files(self.prefix, inputs, 'nm')
        self.assertEqual({key for key in files if key.endswith('.a')},
                         {'lib/libwebp.a', 'lib/libwebpdemux.a', 'lib/libsharpyuv.a'})

    def test_mismatched_release_rejected_before_extraction(self):
        args = SimpleNamespace(archive=self.work / 'archive', sdk_build=self.sdk,
                               sdk_profile=self.profile, with_mux=True, output=self.work / 'build')
        args.archive.write_bytes(b'not the locked release')
        with self.assertRaisesRegex(ValueError, 'release archive'):
            webp.build(args)
        self.assertFalse(args.output.exists())

    def test_unmarked_legacy_target_and_non_boolean_option_rejected(self):
        del self.report['with_mux']
        for flag in (None, False, 1, 'yes'):
            if flag is not None:
                self.report['with_mux'] = flag
            self.write_report()
            with self.subTest(flag=flag), self.assertRaisesRegex(ValueError, 'with-mux'):
                self.load()

    def test_full_receipt_and_second_read(self):
        receipt = self.load()
        self.assertEqual(receipt, {**self.report, 'manifest_sha256': sha_file(self.manifest)})
        mux.verify_mux_target(self.target, self.sdk, self.profile, receipt)
        self.manifest.write_bytes(self.manifest.read_bytes() + b'\n')
        with self.assertRaisesRegex(ValueError, 'changed'):
            mux.verify_mux_target(self.target, self.sdk, self.profile, receipt)

    def test_source_recipe_and_sdk_are_recomputed(self):
        for key in ('builder_sha256', 'fixture_sha256', 'archive_sha256', 'patch_sha256', 'source_lock_sha256',
                    'compiler_wrapper_sha256', 'verifier_sha256', 'sdk_manifest_sha256', 'sdk_profile_sha256'):
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, 'differs'):
                self.manifest.write_bytes(canonical({**self.report, key: '0' * 64}))
                self.load()
        self.write_report()
        (self.sdk / 'sysroot/header.h').write_bytes(b'other sdk')
        with self.assertRaisesRegex(ValueError, 'SDK binding'):
            self.load()

    def test_sdk_tool_and_probe_binding(self):
        with patch.dict(self.tools['x86_64-elf-nm'], sha256='0' * 64):
            with self.assertRaisesRegex(ValueError, 'x86_64-elf-nm'):
                self.load()
        self.probe.write_bytes(self.probe.read_bytes() + b'changed')
        with self.assertRaisesRegex(ValueError, 'differs'):
            self.load()

    def test_rewritten_receipt_cannot_substitute_headers_or_notices(self):
        for name in ('include/webp/mux.h', 'include/webp/encode.h', 'include/webp/mux_types.h',
                     'share/licenses/libwebp/COPYING', 'share/licenses/libwebp/PATENTS'):
            path = self.prefix / name
            original = path.read_bytes()
            path.write_bytes(b'other')
            self.write_report()
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'headers|notice'):
                self.load()
            path.write_bytes(original)

    def test_library_requires_real_target_members(self):
        library = self.libraries['libwebpmux.a']
        library.unlink()
        self.write_report()
        with self.assertRaisesRegex(ValueError, 'missing'):
            self.load()
        library.write_bytes(archive(machine=183))
        self.write_report()
        with self.assertRaisesRegex(ValueError, 'object target'):
            self.load()

    def test_installed_file_replacement_after_admission(self):
        receipt = self.load()
        library = self.libraries['libwebpmux.a']
        library.write_bytes(archive().replace(b'codec.o/', b'other.o/'))
        with self.assertRaisesRegex(ValueError, 'differs'):
            self.load()
        self.write_report()
        with self.assertRaisesRegex(ValueError, 'changed'):
            mux.verify_mux_target(self.target, self.sdk, self.profile, receipt)

    def test_library_functions_checked_individually(self):
        for name, symbol in [('libwebpmux.a', 'WebPNewInternal'), ('libwebpmux.a', 'WebPAnimEncoderAdd'),
                             ('libwebpdemux.a', 'WebPDemuxInternal'), ('libwebp.a', 'WebPEncode'),
                             ('libsharpyuv.a', 'SharpYuvConvert')]:
            self.symbols[name].remove(symbol)
            with self.subTest(symbol=symbol), self.assertRaisesRegex(ValueError, symbol):
                self.load()
            self.symbols[name].add(symbol)


if __name__ == '__main__':
    unittest.main()
