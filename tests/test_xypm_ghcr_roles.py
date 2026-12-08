# SPDX-License-Identifier: Apache-2.0
"""Host-only role boundaries: real helpers with fake API and process calls.

The stage fixtures contain inert, valid XPK data. SDK bundle verification,
artifact transport, tag API responses and publication results are controlled
fixtures; these tests do not qualify an SDK, registry, ELF or guest execution.
Every external process entry point is denied unless a test supplies a fake.
"""
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import build_xypm_ghcr_candidate as candidate_builder
import release_xypm_ghcr as release
import xypm_ghcr_handoff as handoff
from xypm_format import canonical, pack_package, sha_file


class role_fixture(unittest.TestCase):
    token = 'inert-role-test-token'
    actor = 'owner'

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='xos_xypm_roles_')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        environment = patch.dict(os.environ, {
            'GH_TOKEN': self.token, 'GITHUB_ACTOR': self.actor,
            'GITHUB_TRIGGERING_ACTOR': self.actor,
        }, clear=True)
        environment.start()
        self.addCleanup(environment.stop)
        for name in ('run', 'Popen'):
            blocker = patch.object(subprocess, name,
                                   side_effect=AssertionError('unexpected external process'))
            setattr(self, 'blocked_' + name, blocker.start())
            self.addCleanup(blocker.stop)
        self.configurations = []

    def login(self, command, **kwargs):
        self.assertEqual(command[:6], ['oras', 'login', 'ghcr.io', '--username',
                                      self.actor, '--password-stdin'])
        self.assertEqual(command[6], '--registry-config')
        self.assertEqual(len(command), 8)
        self.assertEqual(kwargs, {'input': (self.token + '\n').encode(), 'check': True})
        self.assertNotIn(self.token, '\n'.join(command))
        self.assertNotIn('GH_TOKEN', os.environ)
        self.assertNotIn('GITHUB_TOKEN', os.environ)
        configuration = Path(command[7])
        self.assertEqual(stat.S_IMODE(configuration.stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE(configuration.parent.stat().st_mode), 0o700)
        self.assertEqual(json.loads(configuration.read_bytes()), {'auths': {}})
        self.configurations.append(configuration)
        # Model the credential written by a successful login. It must disappear
        # with the context and must never be included in the transfer payload.
        configuration.write_bytes(canonical({'auths': {'ghcr.io': {'auth': self.token}}}))
        return subprocess.CompletedProcess(command, 0)

    def assert_credentials_removed(self):
        self.assertTrue(self.configurations)
        for path in self.configurations:
            self.assertFalse(path.exists())
            self.assertFalse(path.parent.exists())
        self.assertNotIn('GH_TOKEN', os.environ)


class registry_session_tests(role_fixture):
    def test_token_is_stdin_only_and_private_configuration_is_cleaned(self):
        with patch.object(subprocess, 'run', side_effect=self.login) as run:
            with handoff.registry_session() as configuration:
                self.assertEqual(configuration, self.configurations[0])
                self.assertTrue(configuration.is_file())
                self.assertNotIn('GH_TOKEN', os.environ)
            run.assert_called_once()
        self.assert_credentials_removed()

    def test_body_failure_also_removes_configuration_and_token(self):
        with patch.object(subprocess, 'run', side_effect=self.login), \
                self.assertRaisesRegex(RuntimeError, 'publication failed'):
            with handoff.registry_session():
                raise RuntimeError('publication failed')
        self.assert_credentials_removed()

    def test_login_failure_removes_configuration_before_yield(self):
        def refused(command, **kwargs):
            self.login(command, **kwargs)
            raise subprocess.CalledProcessError(9, command)

        with patch.object(subprocess, 'run', side_effect=refused), \
                self.assertRaises(subprocess.CalledProcessError):
            with handoff.registry_session():
                self.fail('failed registry login yielded a session')
        self.assert_credentials_removed()

    def test_second_token_is_rejected_before_login_or_yield(self):
        os.environ['GITHUB_TOKEN'] = 'inert-second-token'
        with self.assertRaisesRegex(ValueError, 'one scoped publication token'):
            with handoff.registry_session():
                self.fail('ambiguous credentials yielded a session')
        self.blocked_run.assert_not_called()
        self.blocked_Popen.assert_not_called()
        self.assertEqual(self.configurations, [])

    def test_missing_token_or_actor_never_starts_registry_client(self):
        for variable in ('GH_TOKEN', 'GITHUB_ACTOR'):
            with self.subTest(variable=variable), patch.dict(os.environ, {variable: ''}), \
                    self.assertRaises(ValueError):
                with handoff.registry_session():
                    self.fail('missing credential identity yielded a session')
        self.blocked_run.assert_not_called()
        self.blocked_Popen.assert_not_called()


class oras_command_tests(role_fixture):
    def test_config_cwd_and_capture_survive_four_failures_then_success(self):
        configuration, cwd = self.root / 'auth.json', self.root / 'input'
        replies = [subprocess.CompletedProcess([], code, stdout=b'accepted')
                   for code in (7, 7, 7, 7, 0)]
        with patch.object(subprocess, 'run', side_effect=replies) as run, \
                patch.object(release.time, 'sleep') as sleep:
            actual = release.oras('manifest', 'fetch', 'ghcr.io/owner/package@sha256:' + 'a' * 64,
                                  capture=True, cwd=cwd, registry_config=configuration)
        expected = ['oras', 'manifest', 'fetch', 'ghcr.io/owner/package@sha256:' + 'a' * 64,
                    '--registry-config', str(configuration)]
        self.assertEqual(actual, b'accepted')
        self.assertEqual(run.call_args_list, [call(expected, cwd=cwd, stdout=subprocess.PIPE)] * 5)
        self.assertEqual(sleep.call_args_list, [call(1), call(2), call(4), call(8)])

    def test_fifth_failure_raises_without_a_sixth_attempt(self):
        result = subprocess.CompletedProcess(['oras', 'push'], 17)
        with patch.object(subprocess, 'run', return_value=result) as run, \
                patch.object(release.time, 'sleep') as sleep, \
                self.assertRaises(subprocess.CalledProcessError) as caught:
            release.oras('push', 'ghcr.io/owner/package:inert', cwd=self.root,
                         registry_config=self.root / 'auth.json')
        self.assertEqual(caught.exception.returncode, 17)
        self.assertEqual(run.call_count, 5)
        self.assertEqual(sleep.call_args_list, [call(1), call(2), call(4), call(8)])
        for invocation in run.call_args_list:
            self.assertEqual(invocation.kwargs, {'cwd': self.root, 'stdout': None})
            self.assertEqual(invocation.args[0][-2:], ['--registry-config', str(self.root / 'auth.json')])

    def test_duplicate_configuration_cannot_override_the_selected_store(self):
        with self.assertRaisesRegex(ValueError, 'duplicate registry configuration'):
            release.oras('push', '--registry-config', 'other.json',
                         registry_config=self.root / 'auth.json')
        self.blocked_run.assert_not_called()

    def test_anonymous_fetch_uses_an_empty_private_store_and_removes_it(self):
        os.environ.pop('GH_TOKEN')
        for failure in (False, True):
            paths = []

            def command(argv, **kwargs):
                self.assertEqual(argv[:4], ['oras', 'manifest', 'fetch', 'ghcr.io/owner/package:inert'])
                self.assertEqual(argv[4], '--registry-config')
                self.assertEqual(len(argv), 6)
                self.assertEqual(kwargs, {'cwd': None, 'stdout': subprocess.PIPE})
                path = Path(argv[5])
                paths.append(path)
                self.assertEqual(path.read_bytes(), b'{"auths":{}}')
                self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
                if failure:
                    raise OSError('inert registry unavailable')
                return subprocess.CompletedProcess(argv, 0, stdout=b'public bytes')

            with self.subTest(failure=failure), patch.object(subprocess, 'run', side_effect=command):
                if failure:
                    with self.assertRaisesRegex(OSError, 'registry unavailable'):
                        release.anonymous_manifest('ghcr.io/owner/package:inert')
                else:
                    self.assertEqual(release.anonymous_manifest('ghcr.io/owner/package:inert'), b'public bytes')
            self.assertEqual(len(paths), 1)
            self.assertFalse(paths[0].exists())


class stage_gate_tests(role_fixture):
    def setUp(self):
        super().setUp()
        os.environ.update({
            'GITHUB_REPOSITORY': 'owner/project', 'GITHUB_REPOSITORY_ID': '12',
            'GITHUB_RUN_ID': '34', 'GITHUB_RUN_ATTEMPT': '2',
            'GITHUB_SHA': 'a' * 40, 'GITHUB_WORKFLOW_SHA': 'a' * 40,
            'GITHUB_REF_NAME': 'main', 'GITHUB_REF': 'refs/heads/main',
            'GITHUB_EVENT_NAME': 'repository_dispatch', 'GITHUB_REPOSITORY_OWNER': 'owner',
            'XYPM_RELEASE_SOURCE_COMMIT': 'a' * 40, 'XYPM_RELEASE_TAG': 'xypm-release-r3',
            'XYPM_DEFAULT_BRANCH': 'main',
            'GITHUB_WORKFLOW_REF': 'owner/project/.github/workflows/xypm_ghcr_release.yml@refs/heads/main',
            'EXPECTED_CANDIDATE_MANIFEST_SHA256': '1' * 64,
        })
        self.binding = handoff.context()
        self.directory = self.root / 'stage'
        self.revision = 3

    def receive_candidate(self, directory, binding, phase):
        self.assertEqual((binding, phase), (self.binding, 'candidate'))
        candidate = directory / 'candidate'
        candidate.mkdir()
        profile = {'id': release.PROFILE, 'runtime_family': 'glibc', 'features': []}
        (candidate / 'profile.json').write_bytes(canonical(profile))
        (candidate / 'ca.bin').write_bytes(b'inert CA fixture')
        (candidate / 'sources.tar.gz').write_bytes(b'inert source identity fixture')
        for port in release.PORTS:
            tree = self.root / ('payload-' + port)
            payload = {
                f'usr/share/{port}/build_receipt.json': b'{"scope":"inert host role fixture"}\n',
                f'usr/share/{port}/LICENSE': b'Inert test data, no executable payload.\n',
            }
            for name, data in payload.items():
                path = tree / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            receipt = f'usr/share/{port}/build_receipt.json'
            manifest = {
                'format_version': 1, 'id': 'thirdparty.' + port, 'upstream_version': '1.0',
                'revision': self.revision, 'target_profile': release.PROFILE,
                'required_features': [], 'runtime_dependencies': [],
                'files': [{'path': name, 'type': 'file', 'size': len(data),
                           'sha256': hashlib.sha256(data).hexdigest(), 'role': 'data'}
                          for name, data in sorted(payload.items())],
                'licenses': [f'usr/share/{port}/LICENSE'],
                'build_receipt': {'path': receipt, 'sha256': hashlib.sha256(payload[receipt]).hexdigest()},
                'source': 'inert host-only role fixture',
            }
            pack_package(tree, manifest, candidate / (port + '.xpk'))

    def tag_response(self, sha=None):
        return {'ref': 'refs/tags/' + self.binding['tag'],
                'object': {'type': 'commit', 'sha': sha or self.binding['source_commit']}}

    def rejected_stage(self, message, *, bundle_error=None, moved_tag=False):
        with patch.object(handoff, 'receive_phase', side_effect=self.receive_candidate), \
                patch.object(candidate_builder, 'verify_bundle', side_effect=bundle_error) as bundle, \
                patch.object(handoff, 'github_json', return_value=self.tag_response('c' * 40 if moved_tag else None)) as api, \
                patch.object(handoff, 'registry_session', wraps=handoff.registry_session) as session, \
                patch.object(release, 'stage') as publish, patch.object(handoff, 'pack') as transfer, \
                self.assertRaisesRegex(ValueError, message):
            handoff.stage(self.directory, self.binding)
        bundle.assert_called_once_with(self.directory / 'candidate', self.binding['source_commit'])
        if moved_tag:
            api.assert_called_once_with('repos/owner/project/git/ref/tags/xypm-release-r3')
        else:
            api.assert_not_called()
        session.assert_not_called()
        publish.assert_not_called()
        transfer.assert_not_called()
        self.blocked_run.assert_not_called()
        self.blocked_Popen.assert_not_called()
        self.assertFalse((self.directory / 'produced').exists())
        self.assertFalse((self.directory / 'transfer').exists())

    def test_bundle_rejection_precedes_tag_login_publication_and_transfer(self):
        self.rejected_stage('inert bundle refused', bundle_error=ValueError('inert bundle refused'))

    def test_real_candidate_revision_check_precedes_login_and_publication(self):
        self.revision = 4
        self.rejected_stage('package identity or release revision differs')

    def test_real_tag_check_rejects_moved_source_before_login_and_publication(self):
        self.rejected_stage('release tag moved', moved_tag=True)

    def test_success_cleans_credentials_before_verified_metadata_transfer(self):
        def publish(args):
            self.assertNotIn('GH_TOKEN', os.environ)
            self.assertEqual(args.registry_config, self.configurations[0])
            self.assertTrue(args.registry_config.exists())
            self.assertEqual((args.bundle, args.output, args.owner, args.source_url),
                             (self.directory / 'candidate', self.directory / 'produced',
                              'owner', 'https://github.com/owner/project'))
            args.output.mkdir()
            catalog = {'registry_ip': '192.0.2.1', 'blob_ip': '192.0.2.2',
                       'ca_generation': args.ca_generation, 'ca_sha256': sha_file(args.bundle / 'ca.bin'),
                       'packages': {port: {'repository': 'owner/xypm-' + port,
                                          'manifest_sha256': 'd' * 64,
                                          'xpk_sha256': sha_file(args.bundle / (port + '.xpk'))}
                                    for port in release.PORTS}}
            stable = {**catalog, 'packages': {port: {'repository': 'owner/xypm-' + port,
                                                    'channel': release.CHANNEL} for port in release.PORTS}}
            values = {'catalog.json': catalog, 'stable.json': stable,
                      'versions.json': {port: '1.0-r3-glibc-four-ports-v1' for port in release.PORTS},
                      'network.json': {'revision': 2, 'pci_instance': 41, 'resolver': '10.0.2.2',
                                       'egress': [{'cidr': address + '/32', 'protocol': 'tcp', 'ports': [443, 443]}
                                                  for address in ('192.0.2.1', '192.0.2.2')]}}
            for name, value in values.items():
                (args.output / name).write_bytes(canonical(value))
            (args.output / 'not-for-transfer.txt').write_text(self.token)

        actual_pack = handoff.pack

        def transfer(*args):
            self.assert_credentials_removed()
            return actual_pack(*args)

        with patch.object(handoff, 'receive_phase', side_effect=self.receive_candidate), \
                patch.object(candidate_builder, 'verify_bundle'), \
                patch.object(handoff, 'github_json', return_value=self.tag_response()), \
                patch.object(subprocess, 'run', side_effect=self.login), \
                patch.object(release, 'stage', side_effect=publish), \
                patch.object(handoff, 'pack', side_effect=transfer):
            result = handoff.stage(self.directory, self.binding)
        self.assert_credentials_removed()
        received = self.directory / 'transfer'
        self.assertEqual({p.name for p in received.iterdir()}, set(handoff.phase_members['staged']) | {'handoff.json'})
        handoff.verify_local(received, self.binding, 'staged', {'candidate': '1' * 64}, result['manifest_sha256'])
        for path in received.iterdir():
            self.assertNotIn(self.token.encode(), path.read_bytes())


if __name__ == '__main__':
    unittest.main()
