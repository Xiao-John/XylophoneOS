#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Create/verify an inert Actions transfer fixture, never an SDK qualification.

The five release-shaped assets contain schema test constants, not observed
build or guest results. The .tar.zst placeholders are deliberately plain text
and cannot be extracted as an SDK. Use only with pack/receive in read-only CI;
ordinary SDK build and release workflows must not call this fixture.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from sdk_release_handoff import asset_names, context, require, sha

fixture_kind = 'synthetic_inert_artifact_transfer_not_sdk_qualification'
fixture_scope = {
    'kind': fixture_kind,
    'sdk_execution': 'not_run',
    'guest_execution': 'not_run',
    'release_publication': 'not_run',
    'warning': 'Status, markers, exit codes and resource values are schema test constants; no runtime observations.',
}


def write_json(path, value):
    path.write_text(json.dumps(value, sort_keys=True, indent=2) + '\n')


def fixture_hash(label):
    return hashlib.sha256((fixture_kind + ':' + label).encode()).hexdigest()


def create(directory, binding):
    require(binding['mode'] == 'fresh', 'inert fixture requires the fresh transfer schema')
    require(binding['tag'] == 'xos-sdk-glibc-preview-3', 'unexpected inert fixture tag')
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    archives = {}
    for field, suffix in (('archive', '-linux-x86_64.tar.zst'), ('source_archive', '-sources.tar.zst')):
        name = binding['tag'] + suffix
        path = directory / name
        path.write_text('SYNTHETIC INERT ARTIFACT TRANSFER FIXTURE\n'
                        'NOT A ZSTD ARCHIVE; NOT AN SDK; NOT SOURCE MATERIALS.\n'
                        'No SDK, compiler, application or guest has been executed.\n'
                        'Field: ' + field + '\n')
        archives[field] = {'name': name, 'sha256': sha(path)}
    package = {
        'tag': binding['tag'], 'source_commit': binding['source_commit'],
        'fixture': fixture_scope,
        'profile_sha256': fixture_hash('nonexistent-profile'),
        'binding': {'synthetic_fixture': True, 'sdk_tree_sha256': fixture_hash('nonexistent-sdk')},
        'system': {'build_id': 'synthetic-inert-no-guest', 'synthetic_fixture': True},
        **archives,
    }
    write_json(directory / 'package.json', package)
    # These literals exercise the production transfer's existing schema. They
    # are deliberately and visibly labelled as test constants, not evidence.
    qualification = {key: package[key] for key in
                     ('source_commit', 'profile_sha256', 'binding', 'system', 'archive', 'source_archive')}
    qualification.update(fixture=fixture_scope, status='passed', fresh_extraction_verified=True,
                         user_data_preserved=True, applications={})
    for name, marker in (('c', 'GLIBC_KIT_C_OK 2.44'),
                         ('cpp', 'GLIBC_KIT_CPP_OK vector thread exception')):
        qualification['applications'][name] = {
            'synthetic_fixture': True, 'executed': False, 'guest_exit_code': 0,
            'marker': marker, 'resources_before': [0, 0, 0], 'resources_after': [0, 0, 0],
        }
    write_json(directory / 'qualification.json', qualification)
    checksums = sorted(asset_names(binding['tag']) - {'SHA256SUMS'})
    (directory / 'SHA256SUMS').write_text(''.join(sha(directory / name) + '  ' + name + '\n'
                                               for name in checksums))
    (directory / 'release-notes.md').write_text(
        '# Synthetic inert Artifact transfer fixture\n\n'
        'This is a read-only CI protocol test. It is not a release or an SDK/guest qualification.\n'
        'Archive names and qualification fields are schema test constants. The archive files are\n'
        'plain text placeholders; no compiler, SDK launcher, guest, or release publication ran.\n')
    require({path.name for path in directory.iterdir()} ==
            asset_names(binding['tag']) | {'release-notes.md'}, 'fixture asset set differs')
    return {'status': 'created_synthetic_inert_fixture', **fixture_scope}


def verify(directory, binding):
    # Production receive has already checked the independent artifact/manifest
    # digests and all member hashes. This additional assertion prevents the CI
    # result from being mistaken for a real qualification.
    for name in ('package.json', 'qualification.json'):
        value = json.loads((directory / 'assets' / name).read_text())
        require(value['fixture'] == fixture_scope and value['source_commit'] == binding['source_commit'],
                'received data is not the current inert test fixture')
    qualification = json.loads((directory / 'assets/qualification.json').read_text())
    require(all(app['synthetic_fixture'] is True and app['executed'] is False
                for app in qualification['applications'].values()), 'fixture claims an executed application')
    for name in asset_names(binding['tag']):
        if name.endswith('.tar.zst'):
            marker = b'SYNTHETIC INERT ARTIFACT'
            with (directory / 'assets' / name).open('rb') as stream:
                require(stream.read(len(marker)) == marker,
                        'received archive is not a plain-text inert placeholder')
    require('not a release or an SDK/guest qualification' in (directory / 'release-notes.md').read_text(),
            'missing inert fixture notice')
    return {'status': 'verified_synthetic_inert_transfer_only', **fixture_scope}


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('command', choices=('create', 'verify'))
    parser.add_argument('--directory', type=Path, required=True)
    args = parser.parse_args()
    binding = context()
    result = create(args.directory, binding) if args.command == 'create' else verify(args.directory, binding)
    print(json.dumps(result, sort_keys=True))


if __name__ == '__main__':
    main()
