# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Optional newlib builds admit exact locked bytes, never cached executable trees."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

repo_root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(repo_root / 'scripts'))
import build_newlib
import newlib_source
import package_release_sources


class newlib_source_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos_newlib_admission_')
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.canary = self.directory / 'configured'
        self.archive = self.directory / 'fixture.tar.gz'
        self.lock = newlib_source.load_lock()
        configure = ('#!/bin/sh\nprintf verified > "' + str(self.canary) + '"\n').encode()
        with tarfile.open(self.archive, 'w:gz') as archive:
            info = tarfile.TarInfo(self.lock['source_directory'] + '/configure')
            info.size, info.mode = len(configure), 0o755
            archive.addfile(info, io.BytesIO(configure))
        # This test-only, independently supplied lock authorizes exactly the
        # harmless fixture above. The real lock is never rewritten or bypassed.
        self.lock.update(archive_sha256=hashlib.sha256(self.archive.read_bytes()).hexdigest(),
                         archive_bytes=self.archive.stat().st_size)
        self.inputs = self.directory / 'inputs'
        self.inputs.mkdir()

    def test_real_entry_rejects_unpinned_configure_before_any_execution(self):
        cache = self.directory / 'cache'
        planted = cache / self.lock['source_directory']
        planted.mkdir(parents=True)
        (planted / 'configure').write_text('#!/bin/sh\ntouch "' + str(self.canary) + '"\n')
        (planted / 'configure').chmod(0o755)
        result = subprocess.run(['sh', str(repo_root / 'scripts/build_newlib.sh'),
                                 '--archive', str(self.archive), '--output', str(self.directory / 'rejected')],
                                env={**os.environ, 'CACHE': str(cache)}, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('source lock', result.stderr)
        self.assertFalse(self.canary.exists())
        receipt = json.loads((self.directory / 'rejected/receipt.json').read_text())
        self.assertEqual(receipt['status'], 'failed')
        self.assertEqual(receipt['commands'], [])
        self.assertTrue((planted / 'configure').exists())

    def test_verified_snapshot_and_fresh_extraction_do_not_reuse_planted_tree(self):
        with patch.object(newlib_source, 'load_lock', return_value=self.lock):
            admitted = newlib_source.snapshot(self.archive, self.inputs)
            self.archive.write_bytes(b'changed after verification')
            source = newlib_source.extract(admitted, self.directory)
        self.assertTrue((source / 'configure').is_file())
        self.assertFalse(self.canary.exists())
        self.assertEqual(hashlib.sha256(admitted.read_bytes()).hexdigest(), self.lock['archive_sha256'])

    def test_hash_and_size_mismatch_leave_no_admitted_archive(self):
        original = self.archive.read_bytes()
        for changed in (original[:-1], original[:-1] + bytes([original[-1] ^ 1]), original + b'extra'):
            with self.subTest(size=len(changed)):
                self.archive.write_bytes(changed)
                with patch.object(newlib_source, 'load_lock', return_value=self.lock), self.assertRaises(ValueError):
                    newlib_source.snapshot(self.archive, self.inputs)
                self.assertEqual(list(self.inputs.iterdir()), [])
                self.assertFalse(self.canary.exists())

    def test_symlinked_archive_is_not_admitted(self):
        link = self.directory / 'link'
        link.symlink_to(self.archive)
        with patch.object(newlib_source, 'load_lock', return_value=self.lock), self.assertRaises(OSError):
            newlib_source.snapshot(link, self.inputs)
        self.assertEqual(list(self.inputs.iterdir()), [])

    def test_download_failure_discards_partial_bytes_and_retry_starts_fresh(self):
        destination = self.inputs / self.lock['archive']
        class interrupted(io.BytesIO):
            def read(self, size=-1):
                if self.tell():
                    raise OSError('interrupted transport')
                return super().read(2)
        for body in (interrupted(self.archive.read_bytes()), io.BytesIO(b'untrusted bytes'),
                     io.BytesIO(self.archive.read_bytes() + b'extra')):
            with patch.object(newlib_source.urllib.request, 'build_opener') as opener:
                opener.return_value.open.return_value = body
                with self.assertRaises((ValueError, OSError)):
                    newlib_source.download_verified(destination, self.lock)
            self.assertEqual(list(self.inputs.iterdir()), [])
        with patch.object(newlib_source.urllib.request, 'build_opener') as opener:
            opener.return_value.open.return_value = io.BytesIO(self.archive.read_bytes())
            newlib_source.download_verified(destination, self.lock)
            opener.return_value.open.assert_called_once_with(self.lock['upstream_url'], timeout=120)
        self.assertEqual(destination.read_bytes(), self.archive.read_bytes())

    def test_existing_download_destination_is_never_overwritten(self):
        destination = self.inputs / self.lock['archive']
        destination.write_bytes(b'preserved')
        with patch.object(newlib_source.urllib.request, 'build_opener') as opener:
            opener.return_value.open.return_value = io.BytesIO(self.archive.read_bytes())
            with self.assertRaises(FileExistsError):
                newlib_source.download_verified(destination, self.lock)
        self.assertEqual(destination.read_bytes(), b'preserved')

    def test_download_cannot_redirect_to_unofficial_or_plaintext_source(self):
        for url in ('http://sourceware.org/archive', 'https://other.example/archive'):
            with self.subTest(url=url), self.assertRaisesRegex(ValueError, 'official HTTPS'):
                newlib_source.sourceware_redirect().redirect_request(None, None, 302, '', {}, url)

    def test_authorized_fixture_configure_runs_only_after_admission(self):
        tools = self.directory / 'tools'
        tools.mkdir()
        (tools / 'make').write_text('#!/bin/sh\nexit 0\n')
        (tools / 'make').chmod(0o755)
        args = argparse.Namespace(archive=self.archive, output=self.directory / 'build', jobs=1)
        with patch.object(newlib_source, 'load_lock', return_value=self.lock), \
                patch.object(build_newlib, 'load_lock', return_value=self.lock), \
                patch.object(build_newlib, 'apply_patches') as patches, \
                patch.dict(os.environ, {'PATH': str(tools) + os.pathsep + os.defpath}):
            work = build_newlib.build(args)
        self.assertEqual(self.canary.read_text(), 'verified')
        patches.assert_called_once_with(work / self.lock['source_directory'])
        self.assertEqual(json.loads((work / 'receipt.json').read_text())['status'], 'built_unqualified')
        with self.assertRaises(FileExistsError):
            build_newlib.build(args)

    def test_threading_builder_refuses_cached_tree_even_with_archive_option(self):
        work = self.directory / 'old-threading-build'
        work.mkdir()
        result = subprocess.run([sys.executable, str(repo_root / 'scripts/build_threading_newlib.py'),
                                 '--archive', str(self.archive), '--output', str(work)],
                                text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('FileExistsError', result.stderr)
        self.assertFalse(self.canary.exists())

    def test_utf8_generated_library_alias_keeps_existing_hash_semantics(self):
        from build_utf8_newlib import digest
        alias = self.directory / 'generated-libg.a'
        alias.symlink_to(self.archive)
        self.assertEqual(digest(alias), self.lock['archive_sha256'])
        # A generated library alias is a different boundary from an untrusted
        # source archive. The latter remains a regular-file-only input.
        with patch.object(newlib_source, 'load_lock', return_value=self.lock), self.assertRaises(OSError):
            newlib_source.snapshot(alias, self.inputs)

    def test_source_packager_uses_same_lock_and_rejects_arbitrary_tmp_archive(self):
        records = []
        destination = self.inputs / 'source-materials.tar.gz'
        with self.assertRaises(ValueError):
            package_release_sources.copy_newlib_source(self.archive, destination, records)
        self.assertEqual(records, [])
        self.assertFalse(destination.exists())
        with patch.object(package_release_sources, 'newlib_lock', return_value=self.lock):
            package_release_sources.copy_newlib_source(self.archive, destination, records)
        self.assertEqual(destination.read_bytes(), self.archive.read_bytes())
        self.assertTrue(records[0]['verified_against_lock'])

    @unittest.skipUnless(os.environ.get('XOS_NEWLIB_TEST_ARCHIVE'), 'official archive admission is an explicit local check')
    def test_official_locked_archive_extracts_without_executing_upstream_code(self):
        archive = Path(os.environ['XOS_NEWLIB_TEST_ARCHIVE'])
        admitted = newlib_source.snapshot(archive, self.inputs)
        source = newlib_source.extract(admitted, self.directory)
        self.assertEqual(hashlib.sha256(admitted.read_bytes()).hexdigest(), newlib_source.load_lock()['archive_sha256'])
        self.assertTrue((source / 'configure').is_file())
        self.assertTrue((source / 'COPYING.NEWLIB').is_file())
        self.assertFalse(self.canary.exists())


if __name__ == '__main__':
    unittest.main()
