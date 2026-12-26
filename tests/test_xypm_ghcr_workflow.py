# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Reject authority regressions without running the release workflow."""
import copy
from pathlib import Path
import sys
import unittest

import yaml

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'scripts'))
from check_xypm_ghcr_workflow import check_candidate_workflow, check_workflow


class workflow_tests(unittest.TestCase):
    def setUp(self):
        self.document = yaml.safe_load((root / '.github/workflows/xypm_ghcr_release.yml').read_text())

    def test_current_owner_authorized_five_role_workflow(self):
        check_workflow(self.document)

    def reject(self, modify):
        document = copy.deepcopy(self.document)
        modify(document)
        with self.assertRaises(ValueError):
            check_workflow(document)

    def test_mutable_action_or_persisted_checkout(self):
        self.reject(lambda d: d['jobs']['candidate']['steps'][0].update(uses='actions/checkout@v4'))
        self.reject(lambda d: d['jobs']['candidate']['steps'][0]['with'].update({'persist-credentials': True}))

    def test_write_authority_cannot_reach_consumers(self):
        for name in ('candidate', 'qualify', 'smoke'):
            with self.subTest(name=name):
                self.reject(lambda d: d['jobs'][name]['permissions'].update({'packages': 'write'}))

    def test_tag_push_and_non_owner_dispatch_cannot_authorize_publication(self):
        self.reject(lambda d: d.update(on={'push': {'tags': ['xypm-release-r*']}}))
        self.reject(lambda d: d['jobs']['authorize'].pop('if'))
        self.reject(lambda d: d['jobs']['authorize'].update({'if': '${{ github.actor == github.repository_owner }}'}))
        self.reject(lambda d: d['jobs']['candidate'].update(needs=[]))
        self.reject(lambda d: d['jobs']['stage'].update({'if': '${{ success() }}'}))

    def test_authorization_must_bind_trusted_workflow_and_tag(self):
        self.reject(lambda d: d['jobs']['authorize']['steps'][0]['with'].update({'ref': 'refs/tags/untrusted'}))
        self.reject(lambda d: d['jobs']['authorize']['steps'][2]['env'].update(
            XYPM_RELEASE_TAG='xypm-release-r7'))
        self.reject(lambda d: d['jobs']['candidate']['env'].update(
            XYPM_RELEASE_SOURCE_COMMIT='unvalidated'))
        self.reject(lambda d: d['jobs']['stage']['steps'][0]['with'].update(
            {'ref': '${{ needs.authorize.outputs.source_commit }}'}))

    def test_write_runner_cannot_execute_extra_programs(self):
        for name in ('stage', 'promote'):
            with self.subTest(name=name):
                self.reject(lambda d: d['jobs'][name]['steps'].insert(3, {'run': 'candidate/xos-sdk --version'}))
                self.reject(lambda d: d['jobs'][name]['steps'][3].update(run='python3 scripts/build.py'))
                self.reject(lambda d: d['jobs'][name].update({'runs-on': 'self-hosted'}))
                self.reject(lambda d: d['jobs'][name]['steps'][0]['with'].update({'ref': 'another-branch'}))

    def test_copackaged_hash_or_name_only_download_is_not_an_identity(self):
        self.reject(lambda d: d['jobs']['stage']['outputs'].update(manifest_sha256='candidate/SHA256SUMS'))
        self.reject(lambda d: d['jobs']['stage']['steps'][3]['env'].update(EXPECTED_CANDIDATE_ZIP_SHA256='self-supplied'))
        self.reject(lambda d: d['jobs']['qualify']['steps'].insert(2, {
            'uses': 'actions/download-artifact@' + 'a' * 40, 'with': {'name': 'candidate'}}))

    def test_other_attempt_or_phase_upload_is_rejected(self):
        self.reject(lambda d: d['jobs']['candidate']['steps'][-1]['with'].update(name='xypm-candidate'))
        self.reject(lambda d: d['jobs']['stage']['steps'][-1]['with'].update(path='.'))

    def test_dependencies_and_failure_gates_are_mandatory(self):
        self.reject(lambda d: d['jobs']['promote'].update(needs=['candidate']))
        self.reject(lambda d: d['jobs']['promote'].update({'if': 'always()'}))
        self.reject(lambda d: d['jobs']['qualify']['steps'][5].update({'continue-on-error': True}))
        self.reject(lambda d: d['concurrency'].update({'cancel-in-progress': True}))

    def test_ambient_tokens_and_script_interpolation_are_rejected(self):
        self.reject(lambda d: d['env'].update(GH_TOKEN='secret'))
        self.reject(lambda d: d['jobs']['qualify'].update(env={'GITHUB_TOKEN': 'secret'}))
        self.reject(lambda d: d['jobs']['candidate']['steps'][2].update(env={'GH_TOKEN': 'secret'}))
        self.reject(lambda d: d['jobs']['candidate']['steps'][2].update(run='echo ${{ github.ref }}'))

    def test_dispatch_trigger_and_original_prebuilt_stable_image_are_preserved(self):
        self.reject(lambda d: d.update(on={'workflow_dispatch': {}}))
        self.reject(lambda d: d['jobs']['smoke']['steps'].insert(4, {'run': 'python3 scripts/build.py'}))
        self.reject(lambda d: d['jobs']['qualify']['steps'][5].update(run='echo skipped full lifecycle'))


class candidate_workflow_tests(unittest.TestCase):
    def setUp(self):
        self.document = yaml.safe_load((root / '.github/workflows/xypm_ghcr_candidate_security.yml').read_text())

    def test_current_readonly_offline_gate(self):
        check_candidate_workflow(self.document)

    def reject(self, modify):
        document = copy.deepcopy(self.document)
        modify(document)
        with self.assertRaises(ValueError):
            check_candidate_workflow(document)

    def test_publication_authority_or_token_is_rejected(self):
        self.reject(lambda d: d['jobs']['offline_candidate']['permissions'].update({'packages': 'write'}))
        self.reject(lambda d: d['jobs']['offline_candidate'].update(env={'GH_TOKEN': 'inert'}))
        self.reject(lambda d: d.update(on={'push': {'tags': ['xypm-release-r*']}}))

    def test_actual_source_and_full_offline_lifecycle_are_mandatory(self):
        self.reject(lambda d: d['jobs']['offline_candidate']['steps'][3].update(run='echo omitted producer'))
        self.reject(lambda d: d['jobs']['offline_candidate']['steps'][5].update(run='echo omitted lifecycle'))
        self.reject(lambda d: d['jobs']['offline_candidate']['steps'].insert(5, {'run': 'oras tag registry tag'}))

    def test_offline_evidence_cannot_be_a_production_transfer(self):
        self.reject(lambda d: d['jobs']['offline_candidate']['steps'][-1]['with'].update(name='xypm-qualified'))


if __name__ == '__main__':
    unittest.main()
