#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check the XYPm owner-release authority and authenticated artifact graph."""
import argparse
from pathlib import Path
import shlex

import yaml

from check_sdk_release_workflow import check_action_pins, require


checkout = 'actions/checkout@11d5960a326750d5838078e36cf38b85af677262'
setup_python = 'actions/setup-python@ece7cb06caefa5fff74198d8649806c4678c61a1'
setup_oras = 'oras-project/setup-oras@22ce207df3b08e061f537244349aac6ae1d214f6'
upload = 'actions/upload-artifact@ea165f8d65b6e75b540449e92b4886f43607fa02'
phases = {'candidate': 'candidate', 'stage': 'staged', 'qualify': 'qualified', 'promote': 'promoted'}
dependencies = {'candidate': ['authorize'], 'stage': ['authorize', 'candidate'],
                'qualify': ['authorize', 'candidate', 'stage'],
                'promote': ['authorize', 'candidate', 'stage', 'qualify'],
                'smoke': ['authorize', 'candidate', 'stage', 'qualify', 'promote']}


def expression(value):
    return '${{ ' + value + ' }}'


def token_inputs(needs):
    result = {'GH_TOKEN': expression('github.token')}
    for job in needs:
        if job == 'authorize':
            continue
        for key, field in (('ID', 'artifact_id'), ('ZIP_SHA256', 'artifact_sha256'),
                           ('MANIFEST_SHA256', 'manifest_sha256')):
            result['EXPECTED_' + phases[job].upper() + '_' + key] = expression('needs.' + job + '.outputs.' + field)
    return result


def command(step):
    return shlex.split(step.get('run', '').replace('\\\n', ''))


def check_transfer(job, name, step_id):
    require(job['outputs'] == {
        'artifact_id': expression('steps.transfer.outputs.artifact-id'),
        'artifact_sha256': expression('steps.transfer.outputs.artifact-digest'),
        'manifest_sha256': expression('steps.' + step_id + '.outputs.manifest_sha256')},
        'handoff outputs must come from independent upload and producer steps')
    steps = [step for step in job['steps'] if step.get('id') == 'transfer']
    folder = 'xypm-candidate-transfer' if name == 'candidate' else 'xypm-' + name + '/transfer'
    if name == 'qualify':
        folder = 'xypm-qualified/transfer'
    require(len(steps) == 1 and steps[0].get('uses') == upload and
            set(steps[0]) == {'name', 'id', 'uses', 'with'} and steps[0]['with'] == {
                'name': 'xypm-' + phases[name] + '-' + expression('github.run_id') + '-' + expression('github.run_attempt'),
                'path': expression('runner.temp') + '/' + folder,
                'if-no-files-found': 'error', 'compression-level': 0, 'retention-days': 7},
            'handoff upload must contain only this phase from this successful attempt')


def check_workflow(document):
    check_action_pins(document)
    events = document.get('on', document.get(True, {}))
    require(events == {'repository_dispatch': {'types': ['xypm-ghcr-release']}},
            'XYPm release must use the trusted default-branch dispatch trigger')
    require(document.get('permissions') == {'contents': 'read'}, 'global release authority must be read-only')
    require(document.get('concurrency') == {'group': 'xypm-public-ghcr-release', 'cancel-in-progress': False},
            'release promotion must remain serialized')
    require(not {'GH_TOKEN', 'GITHUB_TOKEN'} & set(document.get('env', {})), 'global token is forbidden')
    jobs = document['jobs']
    require(set(jobs) == {'authorize'} | set(dependencies),
            'release requires owner authorization and five separate authority roles')
    authorize = jobs['authorize']
    require(authorize.get('if') == expression(
                'github.actor == github.repository_owner && github.triggering_actor == github.repository_owner') and
            authorize.get('runs-on') == 'ubuntu-22.04' and
            authorize.get('timeout-minutes') == 10 and
            authorize.get('permissions') == {'contents': 'read'} and
            not {'needs', 'environment', 'container', 'services'} & set(authorize),
            'authorization must be an owner-only read job on the trusted workflow')
    require(authorize.get('outputs') == {
        'source_commit': expression('steps.release.outputs.source_commit'),
        'tag': expression('steps.release.outputs.tag'),
        'default_branch': expression('steps.release.outputs.default_branch')},
        'authorization outputs must come from the trusted release validator')
    authorization_steps = authorize['steps']
    require(len(authorization_steps) == 3 and
            authorization_steps[0].get('uses') == checkout and
            authorization_steps[0].get('with') == {'persist-credentials': False} and
            authorization_steps[1].get('uses') == setup_python and
            authorization_steps[1].get('with') == {'python-version': '3.12'},
            'authorization must execute only from the default-branch checkout')
    authorization = authorization_steps[2]
    require(authorization.get('id') == 'release' and
            authorization.get('env') == {
                'GH_TOKEN': expression('github.token'),
                'XYPM_RELEASE_EVENT_TYPE': expression('github.event.action'),
                'XYPM_RELEASE_TAG': expression('github.event.client_payload.tag')} and
            command(authorization) == ['python3', 'scripts/xypm_ghcr_handoff.py', 'authorize-release'],
            'authorization must validate the owner dispatch and release tag')
    release_environment = {
        'XYPM_RELEASE_SOURCE_COMMIT': expression('needs.authorize.outputs.source_commit'),
        'XYPM_RELEASE_TAG': expression('needs.authorize.outputs.tag'),
        'XYPM_DEFAULT_BRANCH': expression('needs.authorize.outputs.default_branch')}
    release_gate = expression(
        'success() && github.actor == github.repository_owner && github.triggering_actor == github.repository_owner')
    for name in dependencies:
        job = jobs[name]
        require(job.get('runs-on') == 'ubuntu-22.04' and not {'container', 'services'} & set(job),
                'each release role requires a fresh hosted runner')
        require(job.get('needs', []) == dependencies[name] and job.get('if') == release_gate and
                type(job.get('timeout-minutes')) is int and 0 < job['timeout-minutes'] <= 100 and
                'continue-on-error' not in job, 'release graph or failure gate differs')
        require(job.get('env') == release_environment,
                'release roles must consume only the validated release identity')
        expected = {'contents': 'read'}
        if name != 'candidate':
            expected['actions'] = 'read'
        if name in ('stage', 'promote'):
            expected['packages'] = 'write'
        require(job.get('permissions') == expected, 'role has unexpected permissions: ' + name)
        require(not {'GH_TOKEN', 'GITHUB_TOKEN'} & set(job.get('env', {})), 'job token must not be ambient')
        for step in job['steps']:
            require('${{' not in step.get('run', ''), 'expressions must enter through quoted environment variables')
            require(not step.get('uses', '').startswith('actions/download-artifact@'),
                    'artifacts require the fail-closed authenticated receiver')
            require(not step.get('continue-on-error'), 'release failures must stop their dependent jobs')
        token_steps = [step for step in job['steps']
                       if {'GH_TOKEN', 'GITHUB_TOKEN'} & set(step.get('env', {}))]
        if name == 'candidate':
            require(not token_steps, 'candidate build cannot receive an API token')
        else:
            require(len(token_steps) == 1 and token_steps[0]['env'] == token_inputs(dependencies[name]),
                    'receiver inputs must be exact independent dependency outputs')
        if name in ('stage', 'promote'):
            steps = job['steps']
            require(len(steps) == 5 and steps[0].get('uses') == checkout and
                    steps[0].get('with') == {'persist-credentials': False} and
                    steps[1].get('uses') == setup_python and steps[1].get('with') == {'python-version': '3.12'} and
                    steps[2].get('uses') == setup_oras and steps[2].get('with') == {'version': '1.3.0'} and
                    all(set(step) <= {'uses', 'with'} for step in steps[:3]),
                    'write runner may only set up the trusted receiver and pinned ORAS')
            require(steps[3] is token_steps[0] and steps[3].get('id') == name and
                    set(steps[3]) == {'name', 'id', 'env', 'run'} and command(steps[3]) == [
                        'python3', 'scripts/xypm_ghcr_handoff.py', name,
                        '--directory', '$RUNNER_TEMP/xypm-' + name],
                    'write runner may execute only the inert authenticated role')
            check_transfer(job, name, name)
        elif name in ('qualify', 'smoke'):
            require(command(token_steps[0]) == [
                'python3', 'scripts/xypm_ghcr_handoff.py', 'receive-required',
                '--role', name, '--directory', 'xypm-inputs'], 'read token escaped its inert receiver')
            runs = '\n'.join(step.get('run', '') for step in job['steps'])
            require('release_xypm_ghcr.py' not in runs and 'oras ' not in runs,
                    'read-only consumers cannot invoke registry publication')
            if name == 'qualify':
                require('--full-lifecycle' in runs and 'for config in catalog stable' in runs and
                        '--output-dir "build/ghcr-system-$config"' in runs,
                        'all four lifecycles and both prepromotion images are required')
                selected = [step for step in job['steps'] if step.get('id') == 'qualify']
                require(len(selected) == 1 and command(selected[0]) == [
                    'python3', 'scripts/xypm_ghcr_handoff.py', 'qualify', '--inputs', 'xypm-inputs',
                    '--catalog-system', 'build/ghcr-system-catalog', '--stable-system', 'build/ghcr-system-stable',
                    '--report', 'candidate-evidence/report.json', '--directory', '$RUNNER_TEMP/xypm-qualified'],
                    'qualification must bind the actual reports and both complete systems')
                check_transfer(job, name, name)
            else:
                require('scripts/build.py' not in runs and '--archive xypm-inputs/qualified/stable-system.tar' in runs and
                        '--package zstd' in runs and 'xypm_ghcr_handoff.py verify-smoke' in runs,
                        'smoke must consume the same qualified stable image without rebuilding')
        else:
            check_transfer(job, name, 'pack')
        checkout_step = job['steps'][0]
        checkout_inputs = {'persist-credentials': False}
        if name in ('candidate', 'qualify', 'smoke'):
            checkout_inputs['ref'] = expression('needs.authorize.outputs.source_commit')
        require(checkout_step.get('uses') == checkout and checkout_step.get('with') == checkout_inputs,
                'release role checked out code outside its validated authority boundary')
    runs = '\n'.join(step.get('run', '') for name in dependencies for step in jobs[name]['steps'])
    require('$GITHUB_REF_NAME' not in runs and '--source-commit "$GITHUB_SHA"' not in runs and
            'xypm-build "$revision" "$GITHUB_SHA"' not in runs and
            'xypm-qualify "$GITHUB_SHA"' not in runs and 'xypm-smoke "$GITHUB_SHA"' not in runs,
            'release phases must not reinterpret the dispatch workflow commit as an unvalidated tag')


def check_candidate_workflow(document):
    check_action_pins(document)
    events = document.get('on', document.get(True, {}))
    require(set(events) == {'pull_request'} and
            events['pull_request']['types'] == ['opened', 'reopened', 'synchronize'] and
            bool(events['pull_request'].get('paths')), 'candidate regression must be a scoped read-only PR gate')
    require(document.get('permissions') == {'contents': 'read'} and
            set(document['jobs']) == {'offline_candidate'}, 'unexpected candidate gate authority')
    job = document['jobs']['offline_candidate']
    require(job.get('permissions') == {'contents': 'read'} and job.get('runs-on') == 'ubuntu-22.04' and
            not {'outputs', 'environment', 'secrets', 'container', 'services'} & set(job),
            'offline gate must not produce publication outputs or inherit write authority')
    for scope in (document, job, *job['steps']):
        require(not {'GH_TOKEN', 'GITHUB_TOKEN'} & set(scope.get('env', {})),
                'offline execution must not receive a GitHub token')
    runs = '\n'.join(step.get('run', '') for step in job['steps'])
    require('${{' not in runs and 'xypm_ghcr_handoff.py' not in runs and
            'release_xypm_ghcr.py' not in runs and 'oras ' not in runs,
            'offline gate cannot invoke production handoff or publication')
    require('export XOS_RELEASE_REVISION=1' in runs and
            'prepare --directory ghcr-build --source-commit "$GITHUB_SHA"' in runs and
            'build --directory ghcr-build --source-commit "$1"' in runs and
            "xypm-readonly-candidate \"$GITHUB_SHA\"" in runs,
            'offline producer must bind its synthetic revision to the actual PR source')
    require('unpack-sdk --bundle ghcr-build/candidate --output build/xypm-pr-sdk' in runs and
            '--output-dir build/xypm-pr-system' in runs and
            '--sdk build/xypm-pr-sdk --source-commit "$1"' in runs and
            '--full-lifecycle --offline-lifecycle-only' in runs and
            '--catalog' not in runs and '--expected' not in runs and
            'xypm-readonly-offline "$GITHUB_SHA"' in runs,
            'offline gate must restore the original SDK and exercise the no-catalog lifecycle subset')
    uploads = [step for step in job['steps'] if step.get('uses', '').startswith('actions/upload-artifact@')]
    require(len(uploads) == 1 and uploads[0].get('uses') == upload and uploads[0]['with']['name'] ==
            'xypm-readonly-offline-lifecycle-' + expression('github.run_id') + '-' + expression('github.run_attempt'),
            'offline evidence must not impersonate a production phase')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    path = args.root / '.github/workflows/xypm_ghcr_release.yml'
    check_workflow(yaml.safe_load(path.read_text()))
    check_candidate_workflow(yaml.safe_load((args.root / '.github/workflows/xypm_ghcr_candidate_security.yml').read_text()))
    print('XYP_M_GHCR_AUTHORITY_PASS')


if __name__ == '__main__':
    main()
