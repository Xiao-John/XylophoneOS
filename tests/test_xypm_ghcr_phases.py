# SPDX-License-Identifier: Apache-2.0
"""Real-format cross-phase admission; no SDK, guest or registry execution."""
from contextlib import nullcontext
import copy
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import release_xypm_ghcr as release
import xypm_ghcr_handoff as handoff
from xypm_format import canonical, sha_file
from xypm_ghcr_provenance_host import candidate_fixture


class phase_tests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='xos_xypm_phases_')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        fixture = candidate_fixture(self.root / 'fixture')
        self.fixture = fixture.__enter__()
        self.addCleanup(fixture.__exit__, None, None, None)
        environment = patch.dict(os.environ, {'GH_TOKEN': '', 'GITHUB_TOKEN': ''})
        environment.start()
        self.addCleanup(environment.stop)
        self.binding = {'repository': 'owner/project', 'repository_id': '12', 'run_id': '34',
                        'run_attempt': '2', 'source_commit': self.fixture.source_commit,
                        'workflow_sha': self.fixture.source_commit, 'event': 'repository_dispatch',
                        'tag': 'xypm-release-r' + str(self.fixture.revision),
                        'workflow_ref': 'owner/project/.github/workflows/xypm_ghcr_release.yml@refs/heads/main'}
        self.inputs = self.root / 'inputs'
        self.inputs.mkdir()
        self.seal(self.fixture.bundle, 'candidate')
        self.catalog, self.stable = self.fixture.catalog(), self.fixture.catalog(channel=True)
        staged = self.root / 'stage-data'
        staged.mkdir()
        self.write(staged / 'catalog.json', self.catalog)
        self.write(staged / 'stable.json', self.stable)
        self.write(staged / 'versions.json', handoff.verify_candidate(self.inputs / 'candidate', self.binding))
        rules = [{'cidr': ip + '/32', 'protocol': 'tcp', 'ports': [443, 443]}
                 for ip in sorted({self.catalog['registry_ip'], self.catalog['blob_ip']})]
        self.write(staged / 'network.json', {'revision': 2, 'pci_instance': 41, 'resolver': '10.0.2.2', 'egress': rules})
        self.write(staged / 'stage-receipt.json', handoff.stage_receipt(
            staged, self.inputs / 'candidate', self.binding, os.environ['EXPECTED_CANDIDATE_MANIFEST_SHA256']))
        self.seal(staged, 'staged')
        self.catalog_system = self.fixture.make_system(self.root / 'catalog-system', self.catalog)
        self.stable_system = self.fixture.make_system(self.root / 'stable-system', self.stable)
        report = self.root / 'qualify-report.json'
        self.write(report, self.fixture.make_report(self.catalog_system, self.catalog))
        output = self.root / 'qualification'
        result = handoff.qualify(self.inputs, self.catalog_system, self.stable_system, report, output, self.binding)
        shutil.copytree(output / 'transfer', self.inputs / 'qualified')
        os.environ['EXPECTED_QUALIFIED_MANIFEST_SHA256'] = result['manifest_sha256']

    @staticmethod
    def write(path, value):
        path.write_bytes(canonical(value))

    def seal(self, source, phase):
        result = handoff.pack(source, self.inputs / phase, self.binding, phase, handoff.expected_parents(phase))
        os.environ['EXPECTED_' + phase.upper() + '_MANIFEST_SHA256'] = result['manifest_sha256']

    def verify(self):
        return handoff.verify_qualified(self.inputs / 'qualified', self.inputs / 'candidate',
                                         self.inputs / 'staged', self.binding, handoff.expected_parents('qualified'))

    def fake_receive(self, directory, binding, phase):
        shutil.copytree(self.inputs / phase, directory / phase)
        return handoff.verify_phase(directory, binding, phase)

    def promoted(self):
        directory = self.root / 'promotion'
        def public_manifest(reference):
            port = reference.split('/xypm-')[1].split('@')[0].split(':')[0]
            return ('manifest ' + port).encode()
        with patch.object(handoff, 'receive_phase', side_effect=self.fake_receive), \
                patch.object(handoff, 'verify_tag'), \
                patch.object(handoff, 'registry_session', return_value=nullcontext(self.root / 'inert-auth.json')), \
                patch.object(release, 'oras', return_value=b'') as oras, \
                patch.object(release, 'anonymous_manifest', side_effect=public_manifest):
            result = handoff.promote(directory, self.binding)
        self.assertEqual(sum(call.args[0] == 'tag' for call in oras.call_args_list), 8)
        shutil.copytree(directory / 'transfer', self.inputs / 'promoted')
        os.environ['EXPECTED_PROMOTED_MANIFEST_SHA256'] = result['manifest_sha256']

    def smoke_report(self):
        path = self.root / 'smoke-report.json'
        self.write(path, self.fixture.make_report(self.stable_system, self.stable,
                   expected_catalog=self.catalog, full_lifecycle=False, names=['zstd']))
        return path

    def test_complete_proof_chain_and_same_image_smoke(self):
        self.verify()
        self.promoted()
        with patch.object(handoff.subprocess, 'run', side_effect=AssertionError('unexpected execution')), \
                patch.object(handoff.subprocess, 'Popen', side_effect=AssertionError('unexpected execution')):
            result = handoff.verify_smoke(self.inputs, self.stable_system, self.smoke_report(), self.binding)
        self.assertEqual(result['status'], 'passed_same_prebuilt_channel_image')
        self.assertEqual({p.name for p in (self.inputs / 'promoted').iterdir()}, {'handoff.json', 'promotion-receipt.json'})

    def test_qualified_status_scope_lifecycle_and_after_identity_are_required(self):
        path = self.inputs / 'qualified/qualify-report.json'
        original = json.loads(path.read_bytes())
        mutations = [lambda r: r.update(status='failed'),
                     lambda r: r.update(qualification_scope='offline_lifecycle_only'),
                     lambda r: r.update(full_lifecycle=False),
                     lambda r: r['packages'].pop('lua'),
                     lambda r: r['lifecycle']['zstd'].update(checks=['install']),
                     lambda r: r['inputs_after'].update(source_commit='c' * 40),
                     lambda r: r['inputs_before']['candidate'].update(sdk_tree_sha256='0' * 64)]
        for index, modify in enumerate(mutations):
            report = copy.deepcopy(original)
            modify(report)
            self.write(path, report)
            with self.subTest(index=index), self.assertRaises(ValueError):
                self.verify()

    def test_other_stable_iso_is_rejected(self):
        path = self.inputs / 'qualified/stable.iso'
        path.write_bytes((self.inputs / 'qualified/catalog.iso').read_bytes())
        with self.assertRaisesRegex(ValueError, 'qualified image'):
            self.verify()

    def test_stable_archive_cannot_be_another_catalog_system(self):
        target = self.inputs / 'qualified'
        for suffix in ('-system.tar', '-manifest.json', '.iso'):
            shutil.copyfile(target / ('catalog' + suffix), target / ('stable' + suffix))
        with self.assertRaisesRegex(ValueError, 'staged catalog'):
            self.verify()

    def test_qualification_receipt_must_bind_both_parent_artifacts(self):
        path = self.inputs / 'qualified/qualification-receipt.json'
        receipt = json.loads(path.read_bytes())
        receipt['parents']['candidate'] = '0' * 64
        self.write(path, receipt)
        with self.assertRaisesRegex(ValueError, 'qualification receipt'):
            self.verify()

    def test_other_owner_or_package_revision_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'revision differs'):
            handoff.verify_candidate(self.inputs / 'candidate', {**self.binding, 'tag': 'xypm-release-r8'})
        path = self.inputs / 'staged/catalog.json'
        catalog = json.loads(path.read_bytes())
        catalog['packages']['zstd']['repository'] = 'other/xypm-zstd'
        self.write(path, catalog)
        with self.assertRaisesRegex(ValueError, 'repository differs'):
            self.verify()

    def test_authenticated_but_failed_qualification_never_logs_in(self):
        source = self.inputs / 'qualified'
        report = json.loads((source / 'qualify-report.json').read_bytes())
        report['status'] = 'failed'
        self.write(source / 'qualify-report.json', report)
        # Model a buggy trusted producer, with an authentic but failed report.
        # Transport authentication alone cannot authorize promotion.
        repacked = self.root / 'repacked-failed'
        result = handoff.pack(source, repacked, self.binding, 'qualified', handoff.expected_parents('qualified'))
        shutil.rmtree(source)
        repacked.rename(source)
        os.environ['EXPECTED_QUALIFIED_MANIFEST_SHA256'] = result['manifest_sha256']
        with patch.object(handoff, 'receive_phase', side_effect=self.fake_receive), \
                patch.object(handoff, 'registry_session') as login, \
                patch.object(release, 'promote') as publish, self.assertRaises(ValueError):
            handoff.promote(self.root / 'rejected-promotion', self.binding)
        login.assert_not_called()
        publish.assert_not_called()

    def test_other_promoted_parent_is_rejected(self):
        self.promoted()
        path = self.inputs / 'promoted/promotion-receipt.json'
        proof = json.loads(path.read_bytes())
        proof['parents']['qualified'] = '0' * 64
        self.write(path, proof)
        with self.assertRaisesRegex(ValueError, 'promotion receipt'):
            handoff.verify_promoted(self.inputs / 'promoted', self.inputs / 'staged', self.inputs / 'qualified',
                                     self.binding, handoff.expected_parents('promoted'))

    def test_smoke_rejects_rebuilt_or_changed_stable_system(self):
        self.promoted()
        path = self.stable_system / 'xos-install.iso'
        path.write_bytes(path.read_bytes() + b'rebuilt after promotion')
        manifest = json.loads((self.stable_system / 'manifest.json').read_bytes())
        manifest['artifacts']['xos-install.iso'] = {'bytes': path.stat().st_size, 'sha256': sha_file(path)}
        self.write(self.stable_system / 'manifest.json', manifest)
        with self.assertRaisesRegex(ValueError, 'rebuilt or changed'):
            handoff.verify_smoke(self.inputs, self.stable_system, self.smoke_report(), self.binding)

    def test_smoke_requires_named_scope_exact_package_and_after_identity(self):
        self.promoted()
        path = self.smoke_report()
        original = json.loads(path.read_bytes())
        mutations = [lambda r: r.update(status='passed_offline_lifecycle_subset'),
                     lambda r: r.update(qualification_scope='offline_lifecycle_only'),
                     lambda r: r.update(full_lifecycle=True),
                     lambda r: r['inputs_after'].update(expected_catalog_sha256='0' * 64),
                     lambda r: r['packages'].update(lua=r['packages']['zstd']),
                     lambda r: r['packages']['zstd'].update(cold_boot_verified=False)]
        for index, modify in enumerate(mutations):
            report = copy.deepcopy(original)
            modify(report)
            self.write(path, report)
            with self.subTest(index=index), self.assertRaises(ValueError):
                handoff.verify_smoke(self.inputs, self.stable_system, path, self.binding)


if __name__ == '__main__':
    unittest.main()
