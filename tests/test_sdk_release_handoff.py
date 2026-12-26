# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Fail-closed transfer and publication tests; never contact GitHub or run an SDK."""
import copy
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import unittest
from unittest.mock import Mock, patch
import warnings
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import sdk_release_handoff as handoff
import test_glibc_sdk_release_recovery as recovery_fixtures


class release_handoff_tests(unittest.TestCase):
    def setUp(self):
        self.fixture = recovery_fixtures.RecoveryTests('runTest')
        self.fixture.setUp()
        self.addCleanup(self.fixture.tearDown)
        self.root = self.fixture.directory
        self.binding = {'repository': 'example/sdk', 'repository_id': '123', 'head_repository_id': '123', 'run_id': '456',
                        'run_attempt': '2', 'source_commit': self.fixture.source,
                        'head_commit': self.fixture.source,
                        'workflow_sha': self.fixture.validator, 'tag': self.fixture.tag,
                        'mode': 'fresh'}
        self.source = self.root / 'fresh'
        shutil.copytree(self.fixture.assets, self.source)
        (self.source / 'release-notes.md').write_text('A unit-test SDK.\n')

    def pack(self):
        self.packed = self.root / 'packed'
        self.result = handoff.pack(self.source, self.packed, self.binding)

    def write_zip(self, changes=None, extra=(), omit=()):
        path = self.root / 'transfer.zip'
        with warnings.catch_warnings(), zipfile.ZipFile(path, 'w', zipfile.ZIP_STORED) as archive:
            warnings.simplefilter('ignore', UserWarning)
            for item in sorted(self.packed.rglob('*')):
                if item.is_file():
                    name = item.relative_to(self.packed).as_posix()
                    if name not in omit:
                        archive.writestr(name, (changes or {}).get(name, item.read_bytes()))
            for name, data in extra:
                archive.writestr(name, data)
        return path

    def unpack(self, path, binding=None, manifest_digest=None):
        handoff.unpack(path, self.root / 'received', binding or self.binding,
                       handoff.sha(path), manifest_digest or self.result['manifest_sha256'])

    def test_fresh_round_trip_executes_no_consumer(self):
        self.pack()
        with patch.object(handoff, 'subprocess') as process:
            self.unpack(self.write_zip())
            process.Popen.assert_not_called()
            process.run.assert_not_called()
        for name in handoff.payload_names(self.binding):
            self.assertEqual((self.packed / name).read_bytes(), (self.root / 'received' / name).read_bytes())

    def test_recovery_keeps_original_source_and_receipt(self):
        fixture = self.fixture
        proof = {'schema': 1, 'status': 'passed', 'release_id': fixture.release['id'],
                 'source_commit': fixture.source, 'validation_commit': fixture.validator,
                 'download_receipt_sha256': handoff.sha(self.root / 'download-receipt.json'),
                 'original_qualification_sha256': handoff.sha(fixture.assets / 'qualification.json'),
                 'qualification': fixture.qualification}
        (self.root / 'recovery-qualification.json').write_text(json.dumps(proof))
        self.binding.update(mode='recover', source_commit=fixture.validator)
        self.source = self.root
        self.pack()
        self.unpack(self.write_zip())
        recovered = json.loads((self.root / 'received/download-receipt.json').read_text())
        self.assertEqual(recovered['source_commit'], fixture.source)
        self.assertNotEqual(recovered['source_commit'], recovered['validation_commit'])

    def test_zip_digest_is_checked_before_parsing(self):
        self.pack()
        path = self.write_zip()
        with patch.object(handoff.zipfile, 'ZipFile') as parser:
            with self.assertRaisesRegex(ValueError, 'ZIP digest differs'):
                handoff.unpack(path, self.root / 'received', self.binding,
                               '0' * 64, self.result['manifest_sha256'])
            parser.assert_not_called()
        self.assertFalse((self.root / 'received').exists())

    def test_manifest_has_an_independent_digest(self):
        self.pack()
        with self.assertRaisesRegex(ValueError, 'manifest digest differs'):
            self.unpack(self.write_zip(), manifest_digest='0' * 64)
        self.assertFalse((self.root / 'received').exists())

    def test_every_run_binding_is_required(self):
        self.pack()
        path = self.write_zip()
        for key in self.binding:
            with self.subTest(field=key):
                changed = {**self.binding, key: self.binding[key] + '-different'}
                with self.assertRaises(ValueError):
                    self.unpack(path, binding=changed)
        self.assertFalse((self.root / 'received').exists())

    def test_payload_hash_change_is_rejected(self):
        self.pack()
        name = 'assets/' + self.fixture.tag + '-linux-x86_64.tar.zst'
        data = (self.packed / name).read_bytes()
        with self.assertRaisesRegex(ValueError, 'member digest differs'):
            self.unpack(self.write_zip({name: b'x' * len(data)}))

    def test_unexpected_duplicate_missing_and_traversal_members(self):
        self.pack()
        for extra, omit in (([('extra', b'x')], ()), ([('handoff.json', b'{}')], ()),
                            ([('../escape', b'x')], ('release-notes.md',)), ([], ('release-notes.md',))):
            with self.subTest(extra=extra, omit=omit):
                with self.assertRaises(ValueError):
                    self.unpack(self.write_zip(extra=extra, omit=omit))
        self.assertFalse((self.root / 'received').exists())
        self.assertFalse((self.root / 'escape').exists())

    def test_symlink_member_is_rejected(self):
        self.pack()
        info = zipfile.ZipInfo('release-notes.md')
        info.create_system = 3
        info.external_attr = (stat.S_IFLNK | 0o777) << 16
        with self.assertRaisesRegex(ValueError, 'member type'):
            self.unpack(self.write_zip(extra=[(info, b'outside')], omit=('release-notes.md',)))

    def test_input_symlink_and_host_token_are_rejected(self):
        notes = self.source / 'release-notes.md'
        notes.unlink()
        notes.symlink_to(self.fixture.assets / 'package.json')
        with self.assertRaisesRegex(ValueError, 'symlink'):
            self.pack()
        with patch.dict(os.environ, {'GH_TOKEN': 'dummy-token'}):
            with self.assertRaisesRegex(ValueError, 'without a GitHub token'):
                handoff.pack(self.source, self.root / 'token-packed', self.binding)

    def test_metadata_budget_is_enforced_before_decompression(self):
        self.pack()
        path = self.write_zip({'handoff.json': b' ' * (handoff.metadata_limit + 1)})
        with self.assertRaisesRegex(ValueError, 'member type, compression or size'):
            self.unpack(path)
        self.assertFalse((self.root / 'received').exists())

    def test_directory_budget_is_enforced_before_zipfile(self):
        self.pack()
        path = self.write_zip()
        data = bytearray(path.read_bytes())
        struct.pack_into('<L', data, len(data) - 10, handoff.central_limit + 1)
        path.write_bytes(data)
        with patch.object(handoff.zipfile, 'ZipFile') as parser:
            with self.assertRaisesRegex(ValueError, 'directory exceeds'):
                self.unpack(path)
            parser.assert_not_called()

    def test_zip64_directory_is_supported_without_large_allocation(self):
        self.pack()
        path = self.write_zip()
        data = path.read_bytes()
        end = struct.unpack('<4s4H2LH', data[-22:])
        record = struct.pack('<4sQ2H2L4Q', b'PK\x06\x06', 44, 45, 45, 0, 0,
                             end[3], end[4], end[5], end[6])
        locator = struct.pack('<4sLQL', b'PK\x06\x07', 0, len(data) - 22, 1)
        final = struct.pack('<4s4H2LH', b'PK\x05\x06', 0, 0, 0xffff, 0xffff,
                            0xffffffff, 0xffffffff, 0)
        path.write_bytes(data[:-22] + record + locator + final)
        self.unpack(path)

    def test_zip_budget_is_independent_of_single_archive_hash_budget(self):
        self.pack()
        path = self.write_zip()
        # Scale the two budgets down while preserving their relationship: the
        # ZIP is larger than every admitted file. Accidentally reusing sha()
        # for it must fail this real unpack regression, without an 8 GiB test.
        single_limit = max(item.stat().st_size for item in self.packed.rglob('*') if item.is_file())
        self.assertGreater(path.stat().st_size, single_limit)
        expected_zip = hashlib.sha256(path.read_bytes()).hexdigest()
        ordinary_sha = handoff.sha
        def single_archive_sha(candidate):
            if candidate.stat().st_size > single_limit:
                raise ValueError('single archive hash budget exceeded')
            return ordinary_sha(candidate)
        with patch.object(handoff, 'archive_limit', single_limit), \
                patch.object(handoff, 'zip_limit', path.stat().st_size + 1), \
                patch.object(handoff, 'sha', side_effect=single_archive_sha):
            handoff.unpack(path, self.root / 'received', self.binding,
                           expected_zip, self.result['manifest_sha256'])
        self.assertTrue((self.root / 'received/assets/package.json').is_file())
        # The independent total budget is still a hard pre-parser boundary.
        with patch.object(handoff, 'zip_limit', path.stat().st_size - 1), \
                patch.object(handoff.zipfile, 'ZipFile') as parser:
            with self.assertRaisesRegex(ValueError, 'invalid ZIP type or size'):
                handoff.unpack(path, self.root / 'over-budget', self.binding,
                               expected_zip, self.result['manifest_sha256'])
            parser.assert_not_called()
        self.assertFalse((self.root / 'over-budget').exists())

    def artifact(self, path):
        return {'id': 789, 'expired': False, 'name': 'sdk-handoff-456-2',
                'digest': 'sha256:' + handoff.sha(path), 'size_in_bytes': path.stat().st_size,
                'workflow_run': {'id': 456, 'repository_id': 123, 'head_repository_id': 123,
                                 'head_sha': self.binding['source_commit']}}

    def test_api_identity_mismatch_never_downloads(self):
        self.pack()
        path = self.write_zip()
        cases = [('id', 790), ('expired', True), ('name', 'sdk-handoff-456-1'),
                 ('digest', 'sha256:' + '0' * 64), ('size_in_bytes', handoff.zip_limit + 1)]
        for field, value in cases:
            changed = {**self.artifact(path), field: value}
            with self.subTest(field=field), patch.object(handoff, 'gh_json', return_value=changed), \
                    patch.object(handoff.subprocess, 'Popen') as download:
                with self.assertRaisesRegex(ValueError, 'API identity differs'):
                    handoff.receive(self.root / 'received', self.binding, '789', handoff.sha(path),
                                    self.result['manifest_sha256'])
                download.assert_not_called()
        for field, value in (('id', 457), ('repository_id', 124), ('head_repository_id', 124),
                             ('head_sha', '9' * 40)):
            changed = self.artifact(path)
            changed['workflow_run'][field] = value
            with self.subTest(field=field), patch.object(handoff, 'gh_json', return_value=changed), \
                    patch.object(handoff.subprocess, 'Popen') as download:
                with self.assertRaisesRegex(ValueError, 'API identity differs'):
                    handoff.receive(self.root / 'received', self.binding, '789', handoff.sha(path),
                                    self.result['manifest_sha256'])
                download.assert_not_called()

    def test_api_bound_download_round_trip(self):
        self.pack()
        path = self.write_zip()
        process = Mock(stdout=io.BytesIO(path.read_bytes()))
        process.wait.return_value = process.poll.return_value = 0
        with patch.object(handoff, 'gh_json', return_value=self.artifact(path)), \
                patch.object(handoff.subprocess, 'Popen', return_value=process):
            handoff.receive(self.root / 'received', self.binding, '789', handoff.sha(path),
                            self.result['manifest_sha256'])
        self.assertTrue((self.root / 'received/assets/package.json').is_file())
        self.assertFalse((self.root / 'received.zip').exists())

    @unittest.skipUnless(sys.platform == 'linux', 'address-space budget requires Linux')
    def test_valid_large_sdk_streams_under_smaller_memory_budget(self):
        archive_name = self.fixture.tag + '-linux-x86_64.tar.zst'
        with (self.source / archive_name).open('wb') as stream:
            stream.truncate(128 * 1024 * 1024)
        for name in ('package.json', 'qualification.json'):
            value = json.loads((self.source / name).read_text())
            value['archive']['sha256'] = handoff.sha(self.source / archive_name)
            (self.source / name).write_text(json.dumps(value))
        (self.source / 'SHA256SUMS').write_text(''.join(
            handoff.sha(self.source / name) + '  ' + name + '\n'
            for name in sorted(handoff.asset_names(self.fixture.tag) - {'SHA256SUMS'})))
        self.pack()
        path = self.root / 'large.zip'
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_STORED) as archive:
            for item in self.packed.rglob('*'):
                if item.is_file():
                    archive.write(item, item.relative_to(self.packed).as_posix())
        program = '''import json, resource, sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import sdk_release_handoff as handoff
resource.setrlimit(resource.RLIMIT_AS, (96 * 1024 * 1024, 96 * 1024 * 1024))
handoff.unpack(Path(sys.argv[2]), Path(sys.argv[3]), json.loads(sys.argv[4]), sys.argv[5], sys.argv[6])
'''
        result = subprocess.run([sys.executable, '-c', program,
                                 str(Path(handoff.__file__).parent), str(path),
                                 str(self.root / 'received'), json.dumps(self.binding),
                                 handoff.sha(path), self.result['manifest_sha256']],
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.root / 'received/assets' / archive_name).stat().st_size, 128 * 1024 * 1024)

    def test_new_publication_is_draft_first_and_never_updates_a_tag(self):
        self.pack()
        release = self.fixture.release
        responses = [[], [[]], {}, release, release, {**release, 'draft': False}]
        with patch.object(handoff, 'gh_json', side_effect=responses) as api, \
                patch.object(handoff, 'tag_commit', return_value=self.binding['source_commit']), \
                patch.object(handoff.subprocess, 'run') as create:
            result = handoff.publish_fresh(self.packed, self.binding)
        self.assertEqual(result['status'], 'published_qualified_prerelease')
        self.assertIn('--draft', create.call_args.args[0])
        self.assertIn('--verify-tag', create.call_args.args[0])
        writes = [call.args for call in api.call_args_list if '--method' in call.args]
        self.assertEqual([args[2] for args in writes], ['POST', 'PATCH'])
        self.assertTrue(writes[0][0].endswith('/git/refs'))
        self.assertTrue(writes[1][0].endswith('/releases/123'))

    def test_existing_tag_prevents_any_write(self):
        self.pack()
        with patch.object(handoff, 'gh_json', return_value=[{'ref': 'refs/tags/' + self.fixture.tag}]) as api, \
                patch.object(handoff.subprocess, 'run') as create:
            with self.assertRaisesRegex(ValueError, 'tag already exists'):
                handoff.publish_fresh(self.packed, self.binding)
            self.assertEqual(api.call_count, 1)
            create.assert_not_called()

    def test_changed_uploaded_digest_blocks_publication(self):
        self.pack()
        changed = copy.deepcopy(self.fixture.release)
        changed['assets'][0]['digest'] = 'sha256:' + '0' * 64
        with patch.object(handoff, 'gh_json', side_effect=[[], [[]], {}, changed]) as api, \
                patch.object(handoff.subprocess, 'run'):
            with self.assertRaisesRegex(ValueError, 'API digest differs'):
                handoff.publish_fresh(self.packed, self.binding)
        self.assertFalse(any('PATCH' in call.args for call in api.call_args_list))


if __name__ == '__main__':
    unittest.main()
