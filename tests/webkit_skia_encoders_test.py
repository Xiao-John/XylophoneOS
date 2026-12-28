#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise both Skia source selections and their GNU archive admission."""

from pathlib import Path
import re
import struct
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'src/ports/webkit'))
from raster import build_target as raster
from raster import encoder_inputs as consumer
import webkit_skia_raster_guest as guest


enabled = ('SkEncoder.cpp', 'SkICC.cpp', 'SkJPEGWriteUtility.cpp', 'SkJpegEncoderImpl.cpp',
           'SkPngEncoderBase.cpp', 'SkPngEncoderImpl.cpp', 'SkWebpEncoderImpl.cpp')
disabled = ('SkPngEncoder_none.cpp', 'SkJpegEncoder_none.cpp', 'SkWebpEncoder_none.cpp')


def archive_bytes(names, machine=62):
    # GNU ar uses a separate long-name table for the CMake object names.
    def member(token, data):
        header = f'{token:<16}{0:<12}{0:<6}{0:<6}{"644":<8}{len(data):<10}`\n'
        return header.encode() + data + b'\n' * (len(data) % 2)

    header = struct.pack('<16sHHI40x', b'\x7fELF\x02\x01\x01', 1, machine, 1)
    table = b''
    objects = []
    for name in names:
        objects.append(member('/' + str(len(table)), header))
        table += (name + '/\n').encode()
    return b'!<arch>\n' + member('//', table) + b''.join(objects)


class skia_encoder_tests(unittest.TestCase):
    def setUp(self):
        self.work = Path(self.enterContext(TemporaryDirectory()))
        self.archive = self.work / 'libskia_raster.a'
        self.project = self.work / 'CMakeLists.txt'
        self.project.write_text('add_library(Skia STATIC\n    src/core/SkCanvas.cpp\n    src/gpu/gpu.cpp\n)\n')
        self.table = self.work / 'skia_sources.cmake'
        for family, names in {
            'core': ('SkStrikeRef.cpp', 'SkCanvas.cpp'),
            'ports': ('SkFontHost_FreeType.cpp', 'SkFontHost_FreeType_common.cpp', 'SkOSFile_posix.cpp',
                      'SkTypeface_proxy.cpp', 'SkLog_stdio.cpp', 'SkFontMgr_custom.cpp', 'SkFontMgr_custom_empty.cpp'),
            'gpu': ('gpu.cpp',),
            'encode': enabled + disabled,
        }.items():
            directory = self.work / 'src' / family
            directory.mkdir(parents=True)
            for name in names:
                (directory / name).touch()

    def test_table_and_archive_agree_in_both_modes(self):
        for active, wanted in ((False, disabled), (True, enabled)):
            with self.subTest(active=active):
                count = raster.write_sources(self.work, self.table, active)
                paths = re.findall(r'\$\{XOS_SKIA_SOURCE\}/([^"]+)', self.table.read_text())
                self.assertEqual(count, len(paths))
                self.assertEqual(len(paths), len(set(paths)))
                self.assertNotIn('src/gpu/gpu.cpp', paths)
                self.assertEqual([path for path in paths if path.startswith('src/encode/')],
                                 ['src/encode/' + name for name in wanted])
                self.archive.write_bytes(archive_bytes([Path(path).name + '.obj' for path in paths]))
                self.assertEqual(raster.verify_encoder_archive(self.archive, active), count)
                with self.assertRaisesRegex(ValueError, 'encoder archive'):
                    raster.verify_encoder_archive(self.archive, not active)

    def test_missing_source_and_unconditional_encoder_rejected(self):
        (self.work / 'src/encode/SkWebpEncoderImpl.cpp').unlink()
        with self.assertRaisesRegex(ValueError, 'source is missing'):
            raster.write_sources(self.work, self.table, True)
        raster.write_sources(self.work, self.table)
        self.project.write_text('add_library(Skia STATIC\n    src/encode/SkPngEncoder_none.cpp\n)\n')
        with self.assertRaisesRegex(ValueError, 'source list changed'):
            raster.write_sources(self.work, self.table, True)

    def test_incomplete_and_mixed_archives_rejected(self):
        objects = [name + '.obj' for name in enabled]
        for index, source in enumerate(enabled):
            with self.subTest(missing=source), self.assertRaisesRegex(ValueError, source):
                self.archive.write_bytes(archive_bytes(objects[:index] + objects[index + 1:]))
                raster.verify_encoder_archive(self.archive, True)
        for extra in [name + '.obj' for name in disabled] + [enabled[0] + '.o', objects[0]]:
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                self.archive.write_bytes(archive_bytes(objects + [extra]))
                raster.verify_encoder_archive(self.archive, True)
        self.archive.write_bytes(archive_bytes(objects, machine=183))
        with self.assertRaisesRegex(ValueError, 'target mismatch'):
            raster.verify_encoder_archive(self.archive, True)

    def test_consumer_requires_the_same_mux_sdk_and_complete_format_set(self):
        folder = self.work / 'cmake'
        folder.mkdir()
        archive = folder / self.archive.name
        archive.write_bytes(archive_bytes([name + '.obj' for name in enabled]))
        mux = {'manifest_sha256': 'mux', 'sdk_manifest_sha256': 'sdk', 'profile_binding': {'tree': 'profile'}}
        manifest = {'encoding_formats': list(raster.encoding_formats), 'skia_source_count': len(enabled),
                    'webp_target_manifest_sha256': 'mux', 'sdk_manifest_sha256': 'sdk',
                    'webp_verifier_sha256': raster.digest(raster.port.parent / 'webp/mux_target.py'),
                    'artifacts': {'cmake/libskia_raster.a': raster.digest(archive)},
                    'profile_binding': mux['profile_binding']}

        def check(receipt, target=self.work, profile=self.work / 'profile.json'):
            return consumer.encoder_inputs(self.work, receipt, target, self.work, profile)

        with patch.object(consumer, 'load_mux_target', return_value=mux):
            self.assertEqual(check(manifest), mux)
            for key in ('webp_target_manifest_sha256', 'webp_verifier_sha256', 'sdk_manifest_sha256',
                        'profile_binding', 'encoding_formats', 'skia_source_count'):
                with self.subTest(key=key), self.assertRaises(ValueError):
                    check({**manifest, key: 'changed'})
            for key in ('encoding_formats', 'webp_target_manifest_sha256', 'webp_verifier_sha256'):
                with self.subTest(missing=key), self.assertRaisesRegex(ValueError, 'Incomplete'):
                    check({k: v for k, v in manifest.items() if k != key})
            for args in ((None, self.work), (self.work, None)):
                with self.assertRaisesRegex(ValueError, 'require a WebPMux'):
                    check(manifest, *args)
        archive.write_bytes(archive_bytes([name + '.obj' for name in disabled]))
        with self.assertRaisesRegex(ValueError, 'archive differs'):
            check(manifest)
        plain = {'artifacts': {'cmake/libskia_raster.a': raster.digest(archive)}, 'skia_source_count': len(disabled)}
        self.assertIsNone(check(plain, None, None))
        with self.assertRaisesRegex(ValueError, 'Unexpected WebPMux'):
            check(plain)

    def test_guest_uses_both_bound_probes_and_the_current_fixture(self):
        args = SimpleNamespace(target=self.work, webp_target=None, sdk_kit=None)
        self.assertEqual(guest.encoder_probes(args, {}), ())
        args.webp_target = self.work / 'webp'
        with self.assertRaisesRegex(ValueError, 'together'):
            guest.encoder_probes(args, {})
        args.sdk_kit = self.work / 'kit'
        target = {'builder_sha256': guest.digest(guest.port / 'raster/build_target.py'),
                  'artifacts': {'cmake/skia_encoders_probe': 'elf',
                                'project/skia_encoders.cpp': guest.digest(guest.root / 'tests/fixtures/webkit/skia_encoders.cpp')}}
        with patch.object(guest, 'encoder_inputs', return_value={'probe_sha256': 'mux'}) as verify:
            probes = guest.encoder_probes(args, target)
            self.assertEqual([(entry[0], entry[2]) for entry in probes], [('/mux.elf', 'mux'), ('/encoders.elf', 'elf')])
            verify.assert_called_once_with(self.work, target, args.webp_target, args.sdk_kit / 'sdk',
                                           args.sdk_kit / 'profile.json')
            target['artifacts']['project/skia_encoders.cpp'] = 'changed'
            with self.assertRaisesRegex(ValueError, 'fixture changed'):
                guest.encoder_probes(args, target)

    def test_guest_rejects_missing_duplicate_faulted_or_leaked_encoder_execution(self):
        marker = b'XOS_WEBP_MUX_PASS'
        success = marker + b'\r\n[wait] pid=13 kind=exited code=0\r\n'
        guest.check_encoder_output(success, marker, [1, 2], [1, 2])
        for output, after in ((success + success, [1, 2]), (success.replace(marker, b''), [1, 2]),
                              (success.replace(b'exited', b'faulted'), [1, 2]),
                              (success.replace(b'code=0', b'code=1'), [1, 2]), (success, [1, 3])):
            with self.subTest(output=output, after=after), self.assertRaises(AssertionError):
                guest.check_encoder_output(output, marker, [1, 2], after)

    def test_webp_without_mux_rejected_before_output(self):
        # Isolate the preceding SDK and font setup, then run the real WebP admission.
        target = self.work / 'webp'
        target.mkdir()
        (target / 'manifest.json').write_text('{"status":"static_webp_installed"}')
        args = SimpleNamespace(webkit_archive=None, qtbase_archive=None, zlib_archive=None, font_target=self.work,
                               sdk_build=self.work, sdk_profile=self.work / 'profile.json', webp_target=target,
                               output=self.work / 'raster')
        tool = {'sha256': 'a' * 64}
        tools = {'x86_64-elf-' + name: tool for name in ('gcc', 'g++', 'as', 'ld', 'ar', 'ranlib')}
        profile = {'sdk_binding': {'sdk_manifest_sha256': 'b' * 64}}
        self.enterContext(patch.object(raster, 'require_digest'))
        self.enterContext(patch.object(raster, 'sdk_inputs', return_value=(profile, {}, {})))
        self.enterContext(patch.object(raster, 'metadata_snapshot', return_value=({'tools': tools}, 'b' * 64)))
        self.enterContext(patch.object(raster, 'tool_identity', return_value=tool))
        self.enterContext(patch.object(raster, 'font_manifest'))
        with self.assertRaisesRegex(ValueError, 'with-mux'):
            raster.build(args)
        self.assertFalse(args.output.exists())


if __name__ == '__main__':
    unittest.main()
