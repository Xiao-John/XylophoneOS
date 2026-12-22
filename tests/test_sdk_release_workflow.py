# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Negative controls for release authority configuration; no hosted release."""
import copy
from pathlib import Path
import sys
import unittest

import yaml

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import check_sdk_release_workflow as policy


class workflow_authority_tests(unittest.TestCase):
    def setUp(self):
        root = Path(__file__).resolve().parents[1]
        self.workflow = yaml.safe_load((root / '.github/workflows/glibc_sdk_prerelease.yml').read_text())

    def test_current_policy_accepts_split_pipeline(self):
        policy.check_release(self.workflow)

    def test_mutable_action_is_rejected(self):
        self.workflow['jobs']['qualify']['steps'][0]['uses'] = 'actions/checkout@v4'
        with self.assertRaisesRegex(ValueError, 'mutable Action'):
            policy.check_release(self.workflow)

    def test_write_capable_qualification_is_rejected(self):
        self.workflow['jobs']['qualify']['permissions']['contents'] = 'write'
        with self.assertRaisesRegex(ValueError, 'qualification has write'):
            policy.check_release(self.workflow)

    def test_ambient_token_is_rejected(self):
        self.workflow['jobs']['qualify']['env'] = {'GH_TOKEN': '${{ github.token }}'}
        with self.assertRaisesRegex(ValueError, 'ambient'):
            policy.check_release(self.workflow)

    def test_candidate_execution_under_publisher_token_is_rejected(self):
        self.workflow['jobs']['publish']['steps'][-1]['run'] += '\n./received/xos-sdk gcc --version\n'
        with self.assertRaisesRegex(ValueError, 'inert receiver'):
            policy.check_release(self.workflow)

    def test_digest_from_received_metadata_is_rejected(self):
        step = self.workflow['jobs']['publish']['steps'][-1]
        step['env']['EXPECTED_MANIFEST_SHA256'] = '${{ steps.received.outputs.digest }}'
        with self.assertRaisesRegex(ValueError, 'qualified job outputs'):
            policy.check_release(self.workflow)

    def test_automatic_release_trigger_is_rejected(self):
        key = 'on' if 'on' in self.workflow else True
        self.workflow[key]['pull_request'] = {}
        with self.assertRaisesRegex(ValueError, 'explicitly dispatched'):
            policy.check_release(self.workflow)

    def test_persisted_checkout_credentials_are_rejected(self):
        self.workflow['jobs']['publish']['steps'][0]['with']['persist-credentials'] = True
        with self.assertRaisesRegex(ValueError, 'persist'):
            policy.check_release(self.workflow)


if __name__ == '__main__':
    unittest.main()
