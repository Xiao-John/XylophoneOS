#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bounded GNU ar admission, including a large valid archive under an RSS budget."""
from dataclasses import replace
import hashlib
import json
import os
from pathlib import Path
import struct
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'scripts'))
import archive_member_map as archive_map


def header(name, size):
    return (f'{name:<16}{0:<12}{0:<6}{0:<6}{"100644":<8}{size:<10}`\n').encode()


def archive(path, members):
    with path.open('wb') as stream:
        stream.write(b'!<arch>\n')
        for name, data in members:
            stream.write(header(name, len(data)))
            stream.write(data)
            if len(data) % 2:
                stream.write(b'\n')


class archive_budget_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos_ar_budget_')
        self.addCleanup(self.temporary.cleanup)
        self.folder = Path(self.temporary.name)
        self.path = self.folder / 'test.a'

    def test_size_is_rejected_before_any_archive_read(self):
        with self.path.open('wb') as stream:
            stream.truncate(archive_map.default_limits.file_bytes + 1)
        with patch.object(archive_map.os, 'pread', side_effect=AssertionError('body must not be read')):
            with self.assertRaisesRegex(ValueError, 'over-budget'):
                archive_map.read_archive(self.path)
            with self.assertRaisesRegex(ValueError, 'over-budget'):
                archive_map.check_digest(self.path, '0' * 64)

    def test_nonregular_and_symlink_inputs_are_rejected(self):
        os.mkfifo(self.path)
        with self.assertRaisesRegex(ValueError, 'nonregular'):
            archive_map.read_archive(self.path)
        self.path.unlink()
        target = self.folder / 'real.a'
        archive(target, [('one.o/', b'payload')])
        self.path.symlink_to(target)
        with self.assertRaises(OSError):
            archive_map.read_archive(self.path)

    def test_member_size_and_count_budgets(self):
        archive(self.path, [('one.o/', b'a' * 20), ('two.o/', b'b')])
        for limits, message in (
            (replace(archive_map.default_limits, member_bytes=19), 'member-size'),
            (replace(archive_map.default_limits, members=1), 'member-count'),
        ):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                archive_map.read_archive(self.path, limits=limits)

    def test_name_table_individual_and_aggregate_budgets(self):
        archive(self.path, [('//', b'long_first_name.o/\nlong_second_name.o/\n'),
                            ('/0', b'a'), ('/19', b'b')])
        for limits, message in (
            (replace(archive_map.default_limits, name_table_bytes=8), 'long-name-table'),
            (replace(archive_map.default_limits, name_bytes=8), 'member-name'),
        ):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                archive_map.read_archive(self.path, limits=limits)
        archive(self.path, [('one.o/', b'a'), ('two.o/', b'b')])
        with self.assertRaisesRegex(ValueError, 'member-name'):
            archive_map.read_archive(self.path, limits=replace(archive_map.default_limits, name_bytes=4))
        with self.assertRaisesRegex(ValueError, 'aggregate-name'):
            archive_map.read_archive(self.path, limits=replace(archive_map.default_limits, total_name_bytes=9))

    def test_lookup_limit_does_not_prevent_streaming(self):
        archive(self.path, [('one.o/', b'abcdefgh')])
        limits = replace(archive_map.default_limits, materialized_member_bytes=4)
        with archive_map.read_archive(self.path, limits=limits) as index:
            self.assertEqual(index.prefix('one.o', 4), b'abcd')
            self.assertEqual(index.member_digest('one.o'), hashlib.sha256(b'abcdefgh').hexdigest())
            with self.assertRaisesRegex(ValueError, 'materialization'):
                index['one.o']

    def test_index_detects_size_mutation_and_closes(self):
        archive(self.path, [('one.o/', b'abc')])
        with archive_map.read_archive(self.path) as index:
            # A length change is deterministic even when writes share a
            # filesystem timestamp tick. Metadata is not a content snapshot.
            archive(self.path, [('one.o/', b'changed size')])
            with self.assertRaisesRegex(ValueError, 'changed'):
                index.member_digest('one.o')
        with self.assertRaisesRegex(ValueError, 'closed'):
            index.prefix('one.o', 2)

    def test_same_metadata_rewrite_is_rejected_by_content_digest(self):
        archive(self.path, [('one.o/', b'abc')])
        source = self.folder / 'source.c'
        source.write_text('int fixture;\n')
        manifest = {'version': 1, 'build_id': 'fixture', 'archive': self.path.name,
                    'archive_sha256': archive_map.stream_digest(self.path),
                    'generator': 'generator.py',
                    'members': [{'member': 'one.o', 'source': source.name,
                                 'source_sha256': archive_map.stream_digest(source),
                                 'object_sha256': hashlib.sha256(b'abc').hexdigest(),
                                 'declaration_class': 'test'}]}
        manifest_path = self.folder / 'manifest.json'
        manifest_path.write_text(json.dumps(manifest))
        real_identity = archive_map.file_identity
        def same_tick(info):
            return real_identity(info)[:3] + (0, 0)
        # Model identical mtime/ctime without relying on the host clock or
        # changing the content reads/hashes. Device, inode and size stay real.
        with patch.object(archive_map, 'file_identity', side_effect=same_tick):
            self.assertEqual(archive_map.verify_manifest(manifest_path, self.folder, 'fixture')['members'], 1)
            with archive_map.read_archive(self.path) as index:
                archive(self.path, [('one.o/', b'xyz')])
                self.assertEqual(same_tick(os.fstat(index.descriptor)), index.identity)
                self.assertEqual(index.member_digest('one.o'), hashlib.sha256(b'xyz').hexdigest())
                self.assertNotEqual(index.archive_digest(), manifest['archive_sha256'])
                with self.assertRaisesRegex(ValueError, 'sha256 mismatch'):
                    archive_map.verify_manifest(manifest_path, self.folder, 'fixture')

    def test_resident_parser_is_lazy_and_requires_immutable_bytes(self):
        archive(self.path, [('one.o/', b'abc')])
        data = self.path.read_bytes()
        with archive_map.parse_archive(data, 'memory') as index:
            self.assertEqual(index['one.o'], b'abc')
            self.assertEqual(index.archive_digest(), hashlib.sha256(data).hexdigest())
        with self.assertRaisesRegex(ValueError, 'immutable'):
            archive_map.parse_archive(bytearray(data), 'mutable')

    def test_manifest_is_bounded_before_read(self):
        limits = replace(archive_map.default_limits, manifest_bytes=8)
        path = self.folder / 'manifest.json'
        path.write_bytes(b' ' * 9)
        with patch.object(archive_map.os, 'read', side_effect=AssertionError('must not read')):
            with self.assertRaisesRegex(ValueError, 'over-budget'):
                archive_map.load_manifest(path, limits)

    @unittest.skipUnless(sys.platform == 'linux', 'RLIMIT_AS qualification is Linux-specific')
    def test_valid_half_gib_archive_passes_under_96_mib_address_budget(self):
        # Sparse holes keep the fixture cheap on disk; the validator still
        # streams and hashes every logical byte rather than trusting st_blocks.
        prefix = bytearray(64)
        prefix[:7] = b'\x7fELF\x02\x01\x01'
        struct.pack_into('<HHI', prefix, 16, 1, 62, 1)
        member_size = 128 * 1024**2
        member_hash = hashlib.sha256(prefix)
        chunk = b'\0' * (1024 * 1024)
        remaining = member_size - len(prefix)
        while remaining:
            part = min(remaining, len(chunk))
            member_hash.update(chunk[:part])
            remaining -= part
        with self.path.open('wb') as stream:
            stream.write(b'!<arch>\n')
            for i in range(4):
                stream.write(header(f'part{i}.o/', member_size))
                stream.write(prefix)
                stream.seek(member_size - len(prefix), 1)
            stream.truncate()
        source = self.folder / 'source.c'
        source.write_text('int archive_fixture;\n')
        (self.folder / 'user.ld').write_text('OUTPUT_FORMAT(elf64-x86-64)\nENTRY(_start)\n')
        manifest = {'version': 1, 'build_id': 'bounded-large', 'archive': 'test.a',
                    'archive_sha256': archive_map.stream_digest(self.path), 'generator': 'generator.py',
                    'members': [{'member': f'part{i}.o', 'source': 'source.c',
                                 'source_sha256': archive_map.stream_digest(source),
                                 'object_sha256': member_hash.hexdigest(), 'declaration_class': 'test'}
                                for i in range(4)]}
        (self.folder / 'manifest.json').write_text(json.dumps(manifest))
        program = '''
import json, pathlib, resource, sys
resource.setrlimit(resource.RLIMIT_AS, (96 * 1024**2, 96 * 1024**2))
sys.path.insert(0, sys.argv[1])
from archive_member_map import read_archive, verify_manifest
from xypm_sdk_profile import link_inputs
root = pathlib.Path(sys.argv[2])
with read_archive(root / 'test.a') as index:
    assert len(index) == 4 and index.prefix('part0.o', 7) == b'\\x7fELF\\x02\\x01\\x01'
    try: index['part0.o']
    except ValueError: pass
    else: raise AssertionError('unbounded materialization accepted')
    with read_archive(root / 'test.a') as another:
        assert index == another
assert verify_manifest(root / 'manifest.json', root, 'bounded-large')['members'] == 4
assert link_inputs(root, ['test.a'], []) == {'test.a': 4}
print(json.dumps({'status': 'passed', 'logical_archive_bytes': (root / 'test.a').stat().st_size,
                  'address_space_limit_bytes': 96 * 1024**2, 'max_rss_kib': resource.getrusage(resource.RUSAGE_SELF).ru_maxrss}))
'''
        run = subprocess.run([sys.executable, '-c', program, str(root / 'scripts'), str(self.folder)],
                             text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        receipt = json.loads(run.stdout)
        self.assertEqual(receipt['status'], 'passed')
        self.assertGreater(receipt['logical_archive_bytes'], 512 * 1024**2)
        print('large_archive_receipt: ' + json.dumps(receipt, sort_keys=True), flush=True)


class glibc_composition_tests(unittest.TestCase):
    def test_real_ar_replacement_keeps_unchanged_members_and_rejects_extra_change(self):
        from build_glibc_static_cxx import compose_unwinder
        from xypm_sdk_profile import GLIBC_UNWINDER_MEMBERS, GLIBC_UNWINDER_SYMBOLS
        compiler, ar = shutil.which('cc'), shutil.which('ar')
        self.assertTrue(compiler and ar, 'host cc/ar required for the real composition regression')
        with tempfile.TemporaryDirectory(prefix='xos_unwinder_compose_') as temporary:
            directory = Path(temporary)
            source, original = directory / 'original.c', directory / 'original.o'
            source.write_text('void original_member(void) {}\n')
            subprocess.run([compiler, '-c', source, '-o', original], check=True, capture_output=True)
            source = directory / 'replacement.c'
            source.write_text(''.join('extern void ' + symbol + '(void);\n'
                                      for symbol in sorted(GLIBC_UNWINDER_SYMBOLS)) +
                              'void replacement_member(void) {\n' +
                              ''.join(symbol + '();\n' for symbol in sorted(GLIBC_UNWINDER_SYMBOLS)) + '}\n')
            replacement = directory / 'replacement.o'
            subprocess.run([compiler, '-c', source, '-o', replacement], check=True, capture_output=True)
            old, new = directory / 'old', directory / 'new'
            old.mkdir()
            new.mkdir()
            for name in GLIBC_UNWINDER_MEMBERS:
                shutil.copyfile(original, old / name)
                shutil.copyfile(replacement, new / name)
            shutil.copyfile(original, old / 'unchanged.o')
            target = directory / 'libgcc.a'
            subprocess.run([ar, 'rcsD', target, *sorted(old.iterdir())], check=True, capture_output=True)
            def run(_name, command):
                subprocess.run(command, check=True, capture_output=True)
            preserved = compose_unwinder(target, sorted(new.iterdir()), ar, run)
            self.assertEqual(preserved, 1)
            with archive_map.read_archive(target) as index:
                self.assertEqual(index['unchanged.o'], original.read_bytes())
            def corrupt(_name, command):
                run(_name, command)
                shutil.copyfile(replacement, new / 'unchanged.o')
                run('bad-extra-replacement', [ar, 'rcsD', target, new / 'unchanged.o'])
            with self.assertRaisesRegex(ValueError, 'changed other members'):
                compose_unwinder(target, sorted(new.iterdir()), ar, corrupt)


if __name__ == '__main__':
    unittest.main()
