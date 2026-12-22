#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check release authority boundaries (requires the host's PyYAML package)."""
import argparse
from pathlib import Path
import re
import shlex

import yaml


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def check_action_pins(document):
    for job in document.get('jobs', {}).values():
        if 'uses' in job:
            require(re.fullmatch(r'[^\s@]+@[0-9a-f]{40}', job['uses']), 'mutable reusable workflow')
        for step in job.get('steps', []):
            if 'uses' in step:
                require(re.fullmatch(r'[^\s@]+@[0-9a-f]{40}', step['uses']), 'mutable Action reference')
                if step['uses'].startswith('actions/checkout@'):
                    require(step.get('with', {}).get('persist-credentials') is False,
                            'checkout must not persist a token')


def check_release(document):
    check_action_pins(document)
    # PyYAML's YAML 1.1 loader represents an unquoted `on` key as True.
    events = document.get('on', document.get(True, {}))
    require(set(events) == {'workflow_dispatch'}, 'publication must be explicitly dispatched')
    require(document['permissions'] == {'contents': 'read'}, 'global authority must be read-only')
    jobs = document['jobs']
    require(set(jobs) == {'qualify', 'publish'}, 'unexpected release job')
    qualify, publisher = jobs['qualify'], jobs['publish']
    require(qualify['permissions'] == {'contents': 'read'}, 'qualification has write authority')
    require(publisher['permissions'] == {'contents': 'write', 'actions': 'read'} and
            publisher['needs'] == 'qualify', 'publication does not depend on read-only qualification')
    for scope in (document, qualify):
        require(not {'GH_TOKEN', 'GITHUB_TOKEN'} & set(scope.get('env', {})),
                'token must not be ambient during qualification')
    token_steps = [step for step in qualify['steps']
                   if {'GH_TOKEN', 'GITHUB_TOKEN'} & set(step.get('env', {}))]
    require(len(token_steps) == 2 and
            'sdk_release_handoff.py preflight' in token_steps[0]['run'] and
            'recover_glibc_sdk_release.py download' in token_steps[1]['run'],
            'read token escaped the metadata download/preflight steps')
    expected_outputs = {'artifact_id': '${{ steps.transfer.outputs.artifact-id }}',
                        'artifact_sha256': '${{ steps.transfer.outputs.artifact-digest }}',
                        'manifest_sha256': '${{ steps.pack.outputs.manifest_sha256 }}'}
    require(qualify['outputs'] == expected_outputs, 'handoff outputs are not independent step outputs')
    steps = publisher['steps']
    require(len(steps) == 3 and steps[0].get('uses', '').startswith('actions/checkout@') and
            steps[1].get('uses', '').startswith('actions/setup-python@'),
            'publisher must contain only checkout, Python setup and the inert receiver')
    expected = ['python3', 'scripts/sdk_release_handoff.py', 'receive-and-publish',
                '--directory', '$RUNNER_TEMP/verified-sdk-handoff',
                '--artifact-id', '$EXPECTED_ARTIFACT_ID',
                '--artifact-sha256', '$EXPECTED_ARTIFACT_SHA256',
                '--manifest-sha256', '$EXPECTED_MANIFEST_SHA256']
    require(shlex.split(steps[2].get('run', '').replace('\\\n', '')) == expected,
            'publisher executes something other than the inert receiver')
    require(steps[2].get('env') == {
        'GH_TOKEN': '${{ github.token }}',
        'EXPECTED_ARTIFACT_ID': '${{ needs.qualify.outputs.artifact_id }}',
        'EXPECTED_ARTIFACT_SHA256': '${{ needs.qualify.outputs.artifact_sha256 }}',
        'EXPECTED_MANIFEST_SHA256': '${{ needs.qualify.outputs.manifest_sha256 }}'},
        'publisher is not bound to the qualified job outputs')
    for job in jobs.values():
        for step in job['steps']:
            require('${{' not in step.get('run', ''), 'expressions must enter through quoted environment variables')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    workflows = args.root / '.github/workflows'
    for path in sorted(workflows.glob('*.yml')):
        document = yaml.safe_load(path.read_text())
        check_action_pins(document)
        if path.name == 'glibc_sdk_prerelease.yml':
            check_release(document)
    print('SDK_RELEASE_AUTHORITY_PASS')


if __name__ == '__main__':
    main()
