# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Inert transfer adversaries; these tests run no SDK, guest or registry client."""
import hashlib
import io
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import warnings
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import xypm_ghcr_handoff as handoff


class transfer_tests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='xos_xypm_handoff_')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.environment = {
            'GITHUB_REPOSITORY': 'owner/project', 'GITHUB_REPOSITORY_ID': '12',
            'GITHUB_RUN_ID': '34', 'GITHUB_RUN_ATTEMPT': '2',
            'GITHUB_SHA': 'a' * 40, 'GITHUB_WORKFLOW_SHA': 'a' * 40,
            'GITHUB_REF_NAME': 'main', 'GITHUB_REF': 'refs/heads/main',
            'GITHUB_EVENT_NAME': 'repository_dispatch', 'GITHUB_ACTOR': 'owner',
            'GITHUB_TRIGGERING_ACTOR': 'owner',
            'GITHUB_REPOSITORY_OWNER': 'owner', 'XYPM_RELEASE_EVENT_TYPE': 'xypm-ghcr-release',
            'XYPM_RELEASE_SOURCE_COMMIT': 'a' * 40, 'XYPM_RELEASE_TAG': 'xypm-release-r3',
            'XYPM_DEFAULT_BRANCH': 'main',
            'GITHUB_WORKFLOW_REF': 'owner/project/.github/workflows/xypm_ghcr_release.yml@refs/heads/main',
        }
        self.binding = handoff.context(self.environment)
        self.phase = 'staged'
        self.parents = {'candidate': '1' * 64}
        self.source = self.root / 'source'
        self.source.mkdir()
        for name in handoff.phase_members[self.phase]:
            (self.source / name).write_bytes(('inert data: ' + name).encode())
        self.packed = self.root / 'packed'
        self.received = self.root / 'received'
        self.path = self.root / 'transfer.zip'
        self.no_token = patch.dict(os.environ, {'GH_TOKEN': '', 'GITHUB_TOKEN': ''})
        self.no_token.start()
        self.addCleanup(self.no_token.stop)

    def pack(self):
        self.result = handoff.pack(self.source, self.packed, self.binding, self.phase, self.parents)

    def write_zip(self, *, changes=None, omit=(), extra=(), compression=zipfile.ZIP_STORED):
        with warnings.catch_warnings(), zipfile.ZipFile(self.path, 'w', compression=compression) as archive:
            warnings.simplefilter('ignore', UserWarning)
            for item in sorted(self.packed.rglob('*')):
                if item.is_file():
                    name = item.relative_to(self.packed).as_posix()
                    if name not in omit:
                        archive.writestr(name, (changes or {}).get(name, item.read_bytes()))
            for name, data in extra:
                archive.writestr(name, data)
        return self.path

    def unpack(self, **changes):
        args = {'binding': self.binding, 'phase': self.phase, 'parents': self.parents,
                'expected_zip_sha256': hashlib.sha256(self.path.read_bytes()).hexdigest(),
                'expected_manifest_sha256': self.result['manifest_sha256']}
        args.update(changes)
        return handoff.unpack(self.path, self.received, **args)

    def artifact(self):
        return {'id': 56, 'expired': False,
                'name': handoff.artifact_name(self.binding, self.phase),
                'size_in_bytes': self.path.stat().st_size,
                'digest': 'sha256:' + hashlib.sha256(self.path.read_bytes()).hexdigest(),
                'workflow_run': {'id': 34, 'repository_id': 12, 'head_repository_id': 12,
                                 'head_sha': 'a' * 40}}

    def run_identity(self):
        return {'id': 34, 'run_attempt': 2, 'event': 'repository_dispatch', 'head_sha': 'a' * 40,
                'repository': {'id': 12}, 'head_repository': {'id': 12},
                'path': '.github/workflows/xypm_ghcr_release.yml'}

    def receive(self):
        return handoff.receive(self.received, self.binding, self.phase, self.parents, '56',
                               hashlib.sha256(self.path.read_bytes()).hexdigest(),
                               self.result['manifest_sha256'])

    def test_round_trip_preserves_bytes_without_execution(self):
        self.pack()
        self.write_zip(compression=zipfile.ZIP_DEFLATED)
        with patch.object(handoff, 'subprocess') as process:
            self.unpack()
            process.Popen.assert_not_called()
            process.run.assert_not_called()
        handoff.verify_local(self.received, self.binding, self.phase, self.parents,
                             self.result['manifest_sha256'])
        for name in handoff.phase_members[self.phase]:
            self.assertEqual((self.source / name).read_bytes(), (self.received / name).read_bytes())

    def test_context_rejects_other_actor_event_tag_repository_and_workflow(self):
        for name, value in (
                ('GITHUB_EVENT_NAME', 'push'), ('GITHUB_ACTOR', 'collaborator'),
                ('GITHUB_TRIGGERING_ACTOR', 'collaborator'),
                ('GITHUB_REF', 'refs/tags/xypm-release-r3'), ('GITHUB_REF_NAME', 'other'),
                ('XYPM_RELEASE_TAG', 'xypm-release-r0'), ('XYPM_DEFAULT_BRANCH', '../main'),
                ('XYPM_RELEASE_SOURCE_COMMIT', 'b' * 40), ('GITHUB_REPOSITORY_ID', '0'),
                ('GITHUB_REPOSITORY', '../bad'), ('GITHUB_RUN_ATTEMPT', '0'),
                ('GITHUB_SHA', 'a' * 39), ('GITHUB_WORKFLOW_SHA', 'b' * 40),
                ('GITHUB_WORKFLOW_REF', 'owner/project/.github/workflows/other.yml@refs/heads/main')):
            with self.subTest(name=name), self.assertRaises(ValueError):
                handoff.context({**self.environment, name: value})

    def test_owner_dispatch_authorizes_exact_default_branch_tag(self):
        repository = {'id': 12, 'full_name': 'owner/project', 'owner': {'login': 'owner'},
                      'default_branch': 'main'}
        tag = {'ref': 'refs/tags/xypm-release-r3',
               'object': {'type': 'commit', 'sha': 'a' * 40}}
        with patch.object(handoff, 'github_json', side_effect=[repository, tag]) as api:
            result = handoff.authorize_release(self.environment)
        self.assertEqual(result, {'status': 'authorized_owner_default_branch_release',
                                  'source_commit': 'a' * 40, 'tag': 'xypm-release-r3',
                                  'default_branch': 'main'})
        self.assertEqual([item.args[0] for item in api.call_args_list],
                         ['repos/owner/project', 'repos/owner/project/git/ref/tags/xypm-release-r3'])

    def test_non_owner_dispatch_is_rejected_before_tag_lookup(self):
        for variable in ('GITHUB_ACTOR', 'GITHUB_TRIGGERING_ACTOR'):
            with self.subTest(variable=variable), patch.object(handoff, 'github_json') as api, \
                    self.assertRaisesRegex(ValueError, 'actor'):
                handoff.authorize_release({**self.environment, variable: 'collaborator'})
            api.assert_not_called()

    def test_tag_outside_exact_trusted_commit_is_rejected(self):
        repository = {'id': 12, 'full_name': 'owner/project', 'owner': {'login': 'owner'},
                      'default_branch': 'main'}
        tag = {'ref': 'refs/tags/xypm-release-r3',
               'object': {'type': 'commit', 'sha': 'b' * 40}}
        with patch.object(handoff, 'github_json', side_effect=[repository, tag]), \
                self.assertRaisesRegex(ValueError, 'exact trusted'):
            handoff.authorize_release(self.environment)

    def test_parent_set_is_closed_and_independently_bound(self):
        for parents in ({}, {'candidate': '1' * 64, 'extra': '2' * 64}, {'candidate': 'bad'}):
            with self.subTest(parents=parents), self.assertRaises(ValueError):
                handoff.pack(self.source, self.packed, self.binding, self.phase, parents)
        self.pack()
        self.write_zip()
        with self.assertRaisesRegex(ValueError, 'phase, run, parents'):
            self.unpack(parents={'candidate': '2' * 64})

    def test_zip_digest_precedes_zip_parser(self):
        self.pack()
        self.write_zip()
        with patch.object(handoff.zipfile, 'ZipFile') as parser, \
                self.assertRaisesRegex(ValueError, 'ZIP digest differs'):
            self.unpack(expected_zip_sha256='0' * 64)
        parser.assert_not_called()

    def test_manifest_digest_is_independent_of_received_bytes(self):
        self.pack()
        changed = json.loads((self.packed / 'handoff.json').read_bytes())
        changed['binding']['source_commit'] = 'c' * 40
        self.write_zip(changes={'handoff.json': json.dumps(changed).encode()})
        with self.assertRaisesRegex(ValueError, 'manifest digest differs'):
            self.unpack()
        self.assertFalse(self.received.exists())

    def test_every_binding_field_is_compared(self):
        self.pack()
        self.write_zip()
        for key in self.binding:
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, 'phase, run, parents'):
                self.unpack(binding={**self.binding, key: 'other'})

    def test_wrong_phase_cannot_reuse_a_manifest(self):
        self.pack()
        self.write_zip()
        with self.assertRaises(ValueError):
            self.unpack(phase='promoted', parents={**self.parents, 'staged': '2' * 64, 'qualified': '3' * 64})

    def test_payload_change_is_rejected_even_with_fresh_zip_digest(self):
        self.pack()
        self.write_zip(changes={'catalog.json': b'x' * (self.packed / 'catalog.json').stat().st_size})
        with self.assertRaisesRegex(ValueError, 'member digest differs'):
            self.unpack()

    def test_changed_manifest_requires_new_independent_digest(self):
        self.pack()
        changed = json.loads((self.packed / 'handoff.json').read_bytes())
        changed['files']['catalog.json']['sha256'] = '2' * 64
        self.write_zip(changes={'handoff.json': json.dumps(changed).encode()})
        with self.assertRaisesRegex(ValueError, 'manifest digest differs'):
            self.unpack()

    def test_extra_duplicate_missing_and_traversal_members_fail(self):
        self.pack()
        for changes in ({'extra': [('extra', b'x')]}, {'extra': [('catalog.json', b'x')]},
                        {'omit': ('catalog.json',)}, {'extra': [('../escape', b'x')]},
                        {'extra': [('empty/', b'')]}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.write_zip(**changes)
                self.unpack()
        self.assertFalse((self.root / 'escape').exists())

    def test_zip_symlink_is_rejected(self):
        self.pack()
        info = zipfile.ZipInfo('catalog.json')
        info.create_system = 3
        info.external_attr = (stat.S_IFLNK | 0o777) << 16
        self.write_zip(omit=('catalog.json',), extra=[(info, b'other')])
        with self.assertRaisesRegex(ValueError, 'ZIP member type'):
            self.unpack()

    def test_unsupported_compression_is_rejected(self):
        self.pack()
        self.write_zip(compression=zipfile.ZIP_BZIP2)
        with self.assertRaisesRegex(ValueError, 'ZIP member type'):
            self.unpack()

    def test_source_symlink_and_special_file_are_rejected_without_blocking(self):
        member = self.source / 'catalog.json'
        member.unlink()
        member.symlink_to(self.source / 'stable.json')
        with self.assertRaisesRegex(ValueError, 'symlink'):
            self.pack()
        self.packed.rmdir()
        member.unlink()
        os.mkfifo(member)
        with self.assertRaisesRegex(ValueError, 'file type'):
            self.pack()

    def test_per_member_budget_applies_before_copy_or_extract(self):
        with patch.dict(handoff.phase_members[self.phase], {'catalog.json': 1}), \
                self.assertRaisesRegex(ValueError, 'file type or size'):
            self.pack()
        self.packed.rmdir()
        self.pack()
        self.write_zip()
        with patch.dict(handoff.phase_members[self.phase], {'catalog.json': 1}), \
                self.assertRaisesRegex(ValueError, 'ZIP member type'):
            self.unpack()

    def test_manifest_size_must_match_zip_and_cannot_be_boolean(self):
        self.pack()
        for invalid in (True, -1, '2', 3):
            manifest = json.loads((self.packed / 'handoff.json').read_bytes())
            manifest['files']['catalog.json']['size'] = invalid
            raw = json.dumps(manifest).encode()
            self.write_zip(changes={'handoff.json': raw})
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                self.unpack(expected_manifest_sha256=hashlib.sha256(raw).hexdigest())

    def test_duplicate_json_keys_and_oversized_json_are_rejected(self):
        with self.assertRaisesRegex(ValueError, 'duplicate JSON'):
            handoff.strict_json(b'{"schema":1,"schema":2}')
        with patch.object(handoff, 'metadata_limit', 4), self.assertRaisesRegex(ValueError, 'byte budget'):
            handoff.strict_json(b'{"a":1}')

    def test_packer_refuses_ambient_tokens(self):
        for name in ('GH_TOKEN', 'GITHUB_TOKEN'):
            with patch.dict(os.environ, {name: 'inert-unit-test-token'}), self.assertRaisesRegex(ValueError, 'ambient'):
                self.pack()
        self.assertFalse(self.packed.exists())

    def test_local_modification_and_unexpected_members_are_rejected(self):
        self.pack()
        (self.packed / 'catalog.json').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'local handoff member differs'):
            handoff.verify_local(self.packed, self.binding, self.phase, self.parents,
                                 self.result['manifest_sha256'])
        (self.packed / 'unexpected').write_bytes(b'x')
        with self.assertRaisesRegex(ValueError, 'unexpected local'):
            handoff.verify_local(self.packed, self.binding, self.phase, self.parents,
                                 self.result['manifest_sha256'])

    def test_directory_budget_is_checked_before_zipfile_allocates(self):
        self.pack()
        self.write_zip()
        raw = bytearray(self.path.read_bytes())
        offset = raw.rfind(b'PK\x05\x06')
        struct.pack_into('<L', raw, offset + 12, handoff.central_limit + 1)
        self.path.write_bytes(raw)
        with patch.object(handoff.zipfile, 'ZipFile') as parser, self.assertRaisesRegex(ValueError, 'directory'):
            self.unpack()
        parser.assert_not_called()

    def test_standard_zip64_end_records_are_supported(self):
        self.pack()
        self.write_zip()
        raw = self.path.read_bytes()
        end_offset = raw.rfind(b'PK\x05\x06')
        end = struct.unpack('<4s4H2LH', raw[end_offset:])
        record = struct.pack('<4sQ2H2L4Q', b'PK\x06\x06', 44, 45, 45, 0, 0,
                             end[4], end[4], end[5], end[6])
        locator = struct.pack('<4sLQL', b'PK\x06\x07', 0, end_offset, 1)
        placeholder = struct.pack('<4s4H2LH', b'PK\x05\x06', 0, 0, 0xffff, 0xffff,
                                  0xffffffff, 0xffffffff, 0)
        self.path.write_bytes(raw[:end_offset] + record + locator + placeholder)
        self.unpack()

    def test_artifact_api_identity_must_match_before_download(self):
        self.pack()
        self.write_zip()
        mutations = [('id', 57), ('expired', True), ('name', 'another-attempt'),
                     ('digest', 'sha256:' + '0' * 64), ('size_in_bytes', handoff.zip_budget(self.phase) + 1),
                     ('size_in_bytes', True)]
        for key, value in mutations:
            artifact = self.artifact()
            artifact[key] = value
            with self.subTest(key=key), patch.object(handoff, 'github_json', return_value=artifact), \
                    patch.object(handoff, 'bounded_command') as command, self.assertRaisesRegex(ValueError, 'API identity'):
                self.receive()
            command.assert_not_called()
        for key in ('id', 'repository_id', 'head_repository_id', 'head_sha'):
            artifact = self.artifact()
            artifact['workflow_run'][key] = 'wrong'
            with self.subTest(key=key), patch.object(handoff, 'github_json', return_value=artifact), \
                    patch.object(handoff, 'bounded_command') as command, self.assertRaisesRegex(ValueError, 'API identity'):
                self.receive()
            command.assert_not_called()

    def test_current_attempt_event_and_workflow_are_checked(self):
        self.pack()
        self.write_zip()
        for key, value in (('run_attempt', 1), ('event', 'pull_request'), ('path', 'other.yml'),
                           ('head_sha', 'c' * 40), ('repository', {'id': 13}),
                           ('head_repository', {'id': 13})):
            run = {**self.run_identity(), key: value}
            with self.subTest(key=key), patch.object(handoff, 'github_json', side_effect=[self.artifact(), run]), \
                    patch.object(handoff, 'bounded_command') as command, self.assertRaisesRegex(ValueError, 'run API identity'):
                self.receive()
            command.assert_not_called()

    def test_receive_streams_exact_authenticated_zip(self):
        self.pack()
        self.write_zip()
        data = self.path.read_bytes()

        def download(command, output, limit):
            self.assertEqual(command, ['gh', 'api', 'repos/owner/project/actions/artifacts/56/zip'])
            self.assertEqual(limit, len(data))
            return handoff.copy_stream(io.BytesIO(data), output, limit)

        with patch.object(handoff, 'github_json', side_effect=[self.artifact(), self.run_identity()]), \
                patch.object(handoff, 'bounded_command', side_effect=download):
            self.receive()
        self.assertFalse(self.received.with_suffix('.zip').exists())
        self.assertTrue((self.received / 'catalog.json').is_file())

    def test_download_cannot_exceed_api_size_or_return_other_bytes(self):
        self.pack()
        self.write_zip()

        def download(command, output, limit):
            return handoff.copy_stream(io.BytesIO(self.path.read_bytes() + b'oversize'), output, limit)

        with patch.object(handoff, 'github_json', side_effect=[self.artifact(), self.run_identity()]), \
                patch.object(handoff, 'bounded_command', side_effect=download), \
                self.assertRaisesRegex(ValueError, 'byte budget'):
            self.receive()
        self.assertFalse(self.received.exists())

    def test_budget_failure_kills_and_reaps_api_process(self):
        process = Mock()
        process.stdout = io.BytesIO(b'oversized')
        process.poll.return_value = None
        with patch.object(handoff.subprocess, 'Popen', return_value=process), \
                self.assertRaisesRegex(ValueError, 'byte budget'):
            handoff.bounded_command(['inert-command'], io.BytesIO(), 1)
        process.kill.assert_called_once()
        process.wait.assert_called_once()
        self.assertTrue(process.stdout.closed)

    @unittest.skipUnless(sys.platform.startswith('linux'), 'requires Linux address-space limit')
    def test_large_allowed_member_streams_below_its_size_in_memory(self):
        # Exercise real copying, hashing, ZIP writing and extraction. This is
        # inert transport data, deliberately not an SDK qualification fixture.
        code = r'''
import json
from pathlib import Path
import resource
import sys
import zipfile
sys.path.insert(0, sys.argv[1])
import xypm_ghcr_handoff as handoff
resource.setrlimit(resource.RLIMIT_AS, (160 * 1024**2, 160 * 1024**2))
root = Path(sys.argv[2])
source = root / 'large-source'
source.mkdir()
for name in handoff.phase_members['candidate']:
    (source / name).write_bytes(b'inert transport data')
size = 256 * 1024**2
with (source / 'sources.tar.gz').open('wb') as stream:
    stream.truncate(size)
binding = json.loads(sys.argv[3])
packed = root / 'large-packed'
result = handoff.pack(source, packed, binding, 'candidate', {})
archive = root / 'large-transfer.zip'
with zipfile.ZipFile(archive, 'w', zipfile.ZIP_STORED, allowZip64=True) as output:
    for path in sorted(packed.iterdir()):
        output.write(path, path.name)
digest = handoff.file_identity(archive, handoff.zip_budget('candidate'))['sha256']
handoff.unpack(archive, root / 'large-received', binding, 'candidate', {},
               digest, result['manifest_sha256'])
assert (root / 'large-received/sources.tar.gz').stat().st_size == size
print('BOUNDED_TRANSFER_PASS')
'''
        result = subprocess.run([sys.executable, '-c', code,
                                 str(Path(handoff.__file__).parent), str(self.root), json.dumps(self.binding)],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), 'BOUNDED_TRANSFER_PASS')


if __name__ == '__main__':
    unittest.main()
