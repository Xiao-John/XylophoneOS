#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the software SQLite build inputs without a guest or an SDK build."""

import hashlib
import importlib.util
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

builder = Path(__file__).resolve().parents[1] / 'src/ports/webkit/sqlite/build_target.py'
spec = importlib.util.spec_from_file_location('sqlite_builder', builder)
sqlite = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sqlite)


class sqlite_input_tests(unittest.TestCase):
    def setUp(self):
        self.work = Path(self.enterContext(TemporaryDirectory()))
        self.archive = self.work / 'input'
        self.archive.write_bytes(b'release')
        self.notice = self.work / 'notice'
        self.notice.write_bytes(b'notice')
        self.lock = {
            'archive_bytes': 7, 'sha256': hashlib.sha256(b'release').hexdigest(),
            'sha3_256': hashlib.sha3_256(b'release').hexdigest(),
            'license_sha256': hashlib.sha256(b'notice').hexdigest(),
        }

    def test_both_release_hashes_size_and_license_are_required(self):
        sqlite.check_release(self.archive, self.notice, self.lock)
        for key in self.lock:
            with self.subTest(field=key), self.assertRaises(ValueError):
                sqlite.check_release(self.archive, self.notice, {**self.lock, key: 0})

    def test_selected_profile_uses_unix_pthreads(self):
        flags = sqlite.compile_flags
        self.assertIn('-DSQLITE_THREADSAFE=1', flags)
        self.assertIn('-DSQLITE_OS_UNIX=1', flags)
        self.assertFalse(any(item.startswith(('-DSQLITE_OS_OTHER', '-DSQLITE_MUTEX_NOOP',
                                              '-DSQLITE_THREADSAFE=0')) for item in flags))

    def test_missing_threads_or_stubbed_mutex_is_rejected_before_compilation(self):
        profile = self.work / 'profile.json'
        profile.write_bytes(sqlite.canonical({'features': ['cxx_runtime']}))
        args = SimpleNamespace(sdk_build=self.work, sdk_profile=profile, archive=self.archive)
        with patch.object(sqlite, 'check_release'), patch.object(sqlite, 'verify_profile', return_value={}):
            with self.assertRaisesRegex(ValueError, 'thread SDK'):
                sqlite.inputs(args)
            manifest = self.work / 'manifest.json'
            manifest.write_bytes(sqlite.canonical({'stub_functions': ['pthread_mutex_trylock']}))
            profile.write_bytes(sqlite.canonical({'features': ['threads', 'cxx_runtime'],
                                                 'sdk_binding': {'sdk_manifest_sha256': sqlite.sha_file(manifest)}}))
            with self.assertRaisesRegex(ValueError, 'pthread mutexes'):
                sqlite.inputs(args)

    def test_archive_contains_only_the_bound_object_with_all_mutex_references(self):
        def member(name):
            header = f'{name + "/":<16}{0:<12}{0:<6}{0:<6}{"644":<8}{2:<10}`\n'
            return header.encode() + b'ab'

        obj = self.work / 'sqlite3.o'
        obj.write_bytes(b'ab')
        library = self.work / 'libsqlite3.a'
        library.write_bytes(b'!<arch>\n' + member(obj.name))
        with patch.object(sqlite, 'strong_undefined_symbols', return_value=sqlite.mutex_symbols) as symbols:
            sqlite.check_library(library, obj)
            for name in sqlite.mutex_symbols:
                symbols.return_value = sqlite.mutex_symbols - {name}
                with self.subTest(symbol=name), self.assertRaisesRegex(ValueError, 'pthread mutex'):
                    sqlite.check_library(library, obj)
        obj.write_bytes(b'cd')
        with self.assertRaisesRegex(ValueError, 'amalgamation'):
            sqlite.check_library(library, obj)
        obj.write_bytes(b'ab')
        library.write_bytes(library.read_bytes() + member('xos_vfs.o'))
        with self.assertRaisesRegex(ValueError, 'amalgamation'):
            sqlite.check_library(library, obj)


if __name__ == '__main__':
    unittest.main()
