#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Authenticated, bounded data transfers between XYPm release job roles.

Artifact IDs, ZIP digests, manifest digests and parent manifest digests are
independent job outputs. Received files never choose their own trust roots.
This module does not execute a received launcher, SDK, ELF or source archive.
"""
import argparse
from contextlib import contextmanager
import hashlib
import io
import json
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import tempfile
import zipfile

from sdk_release_handoff import copy_stream, digest_value
from xypm_format import MAX_ARCHIVE, canonical, require, verify_package


metadata_limit = 8 * 1024 ** 2
central_limit = 64 * 1024
chunk_size = 1024 * 1024
source_limit = 8 * 1024 ** 3
image_limit = 2 * 1024 ** 3
profile_id = 'xos-x86_64-glibc-four-ports-v1'
ports = ('jq', 'lua', 'lz4', 'zstd')

# Every member is selected by the receiving source, never by a received JSON
# path. Phase schemas also prevent a qualified package being used as a stage.
phase_members = {
    'candidate': {
        'profile.json': metadata_limit, 'xypm.elf': 64 * 1024 ** 2,
        **{port + '.xpk': MAX_ARCHIVE for port in ports},
        'lwip.tar.xz': 128 * 1024 ** 2, 'ca.bin': metadata_limit,
        'sources.tar.gz': source_limit, 'SHA256SUMS': metadata_limit,
        'sdk.tar': 512 * 1024 ** 2,
        'source.json': metadata_limit, 'installer-receipt.json': metadata_limit,
        **{port + '-receipt.json': metadata_limit for port in ports},
    },
    'staged': {name: metadata_limit for name in (
        'catalog.json', 'stable.json', 'versions.json', 'network.json',
        'stage-receipt.json')},
    'qualified': {
        'qualify-report.json': metadata_limit,
        'catalog.iso': image_limit, 'stable.iso': image_limit,
        'catalog-system.tar': image_limit, 'stable-system.tar': image_limit,
        'catalog-manifest.json': metadata_limit, 'stable-manifest.json': metadata_limit,
        'qualification-receipt.json': metadata_limit,
    },
    'promoted': {'promotion-receipt.json': metadata_limit},
}
phase_parents = {
    'candidate': (), 'staged': ('candidate',),
    'qualified': ('candidate', 'staged'),
    'promoted': ('candidate', 'staged', 'qualified'),
}


def context(environment=os.environ):
    result = {key: environment.get(variable, '') for key, variable in (
        ('repository', 'GITHUB_REPOSITORY'), ('repository_id', 'GITHUB_REPOSITORY_ID'),
        ('run_id', 'GITHUB_RUN_ID'), ('run_attempt', 'GITHUB_RUN_ATTEMPT'),
        ('source_commit', 'XYPM_RELEASE_SOURCE_COMMIT'), ('workflow_sha', 'GITHUB_WORKFLOW_SHA'),
        ('workflow_ref', 'GITHUB_WORKFLOW_REF'), ('tag', 'XYPM_RELEASE_TAG'),
        ('event', 'GITHUB_EVENT_NAME'))}
    require(re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', result['repository']),
            'invalid repository')
    for key in ('repository_id', 'run_id', 'run_attempt'):
        require(re.fullmatch(r'[1-9][0-9]{0,19}', result[key]), 'invalid run identity: ' + key)
    for key in ('source_commit', 'workflow_sha'):
        require(re.fullmatch(r'[0-9a-f]{40}', result[key]), 'invalid commit: ' + key)
    default_branch = environment.get('XYPM_DEFAULT_BRANCH', '')
    owner = environment.get('GITHUB_REPOSITORY_OWNER', '')
    actor = environment.get('GITHUB_ACTOR', '')
    triggering_actor = environment.get('GITHUB_TRIGGERING_ACTOR', '')
    require(result['event'] == 'repository_dispatch' and
            re.fullmatch(r'xypm-release-r[1-9][0-9]{0,8}', result['tag']) and
            re.fullmatch(r'[A-Za-z0-9._/-]{1,255}', default_branch) and '..' not in default_branch and
            actor and actor.casefold() == owner.casefold() and
            triggering_actor and triggering_actor.casefold() == owner.casefold() and
            result['source_commit'] == result['workflow_sha'] and
            environment.get('GITHUB_SHA') == result['workflow_sha'] and
            environment.get('GITHUB_REF_NAME') == default_branch and
            environment.get('GITHUB_REF') == 'refs/heads/' + default_branch,
            'XYPm publication requires an owner dispatch on the trusted default branch')
    expected_ref = (result['repository'] + '/.github/workflows/xypm_ghcr_release.yml@refs/heads/' +
                    default_branch)
    require(result['workflow_ref'] == expected_ref, 'unexpected release workflow identity')
    return result


def parents_for(phase, parents):
    require(phase in phase_members and isinstance(parents, dict) and
            set(parents) == set(phase_parents[phase]), 'unexpected phase or parent identity')
    for value in parents.values():
        digest_value(value)
    return parents


def artifact_name(binding, phase):
    require(phase in phase_members, 'unknown handoff phase')
    return 'xypm-' + phase + '-' + binding['run_id'] + '-' + binding['run_attempt']


def zip_budget(phase):
    # Allow stored large artifacts, bounded deflate overhead and the small
    # directory. Per-member expanded limits remain independent of this bound.
    expanded = sum(phase_members[phase].values()) + metadata_limit
    return expanded + expanded // 100 + central_limit + 65557 + 1024


def strict_json(raw):
    require(len(raw) <= metadata_limit, 'JSON metadata exceeds its byte budget')

    def pairs(items):
        result = {}
        for key, value in items:
            require(key not in result, 'duplicate JSON key')
            result[key] = value
        return result

    def invalid_constant(_value):
        raise ValueError('invalid JSON constant')

    value = json.loads(raw.decode('utf-8'), object_pairs_hook=pairs,
                       parse_constant=invalid_constant)
    pending = [(value, 0)]
    while pending:
        item, depth = pending.pop()
        require(depth <= 24, 'JSON nesting exceeds its budget')
        if isinstance(item, dict):
            pending.extend((child, depth + 1) for child in item.values())
        elif isinstance(item, list):
            pending.extend((child, depth + 1) for child in item)
    return value


def regular_stream(path, limit):
    descriptor = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        info = os.fstat(descriptor)
        require(stat.S_ISREG(info.st_mode) and 0 <= info.st_size <= limit,
                'invalid handoff file type or size: ' + path.name)
        return os.fdopen(descriptor, 'rb')
    except BaseException:
        os.close(descriptor)
        raise


def member_stream(root, name, limit):
    require(not root.is_symlink() and root.is_dir(), 'invalid handoff input root')
    path = root
    for part in Path(name).parts:
        require(part not in ('', '.', '..') and not Path(part).is_absolute(),
                'invalid handoff member path')
        path = path / part
        require(not path.is_symlink(), 'symlink in handoff input')
    return regular_stream(path, limit)


def file_identity(path, limit):
    with regular_stream(path, limit) as stream:
        before = os.fstat(stream.fileno())
        digest = hashlib.sha256()
        size = 0
        while data := stream.read(chunk_size):
            size += len(data)
            require(size <= limit, 'file grew beyond its byte budget')
            digest.update(data)
        after = os.fstat(stream.fileno())
        require(size == before.st_size and
                (before.st_size, before.st_mtime_ns, before.st_ctime_ns) ==
                (after.st_size, after.st_mtime_ns, after.st_ctime_ns),
                'file changed while hashing')
        return {'size': size, 'sha256': digest.hexdigest()}


def read_json(path):
    with regular_stream(path, metadata_limit) as stream:
        return strict_json(stream.read(metadata_limit + 1))


def write_json(path, value):
    raw = canonical(value)
    require(len(raw) <= metadata_limit, 'JSON metadata exceeds its byte budget')
    with path.open('xb') as stream:
        stream.write(raw)


def check_manifest(manifest, binding, phase, parents):
    parents_for(phase, parents)
    require(isinstance(manifest, dict) and set(manifest) == {
        'schema', 'binding', 'phase', 'parents', 'files'}, 'invalid handoff manifest fields')
    require(type(manifest['schema']) is int and manifest['schema'] == 1 and
            manifest['binding'] == binding and manifest['phase'] == phase and
            manifest['parents'] == parents and isinstance(manifest['files'], dict) and
            set(manifest['files']) == set(phase_members[phase]),
            'handoff phase, run, parents or members differ')
    for name, limit in phase_members[phase].items():
        entry = manifest['files'][name]
        require(isinstance(entry, dict) and set(entry) == {'size', 'sha256'} and
                type(entry['size']) is int and 0 <= entry['size'] <= limit,
                'invalid manifest member size')
        digest_value(entry['sha256'])
    return manifest


def verify_local(directory, binding, phase, parents, expected_manifest_sha256):
    digest_value(expected_manifest_sha256)
    with member_stream(directory, 'handoff.json', metadata_limit) as stream:
        raw = stream.read(metadata_limit + 1)
    require(hashlib.sha256(raw).hexdigest() == expected_manifest_sha256,
            'handoff manifest digest differs')
    manifest = check_manifest(strict_json(raw), binding, phase, parents)
    actual_names = set()
    for path in directory.rglob('*'):
        require(not path.is_symlink(), 'symlink in received handoff')
        if path.is_dir():
            continue
        actual_names.add(path.relative_to(directory).as_posix())
    require(actual_names == set(phase_members[phase]) | {'handoff.json'},
            'unexpected local handoff members')
    for name, limit in phase_members[phase].items():
        with member_stream(directory, name, limit):
            pass
        require(file_identity(directory / name, limit) == manifest['files'][name],
                'local handoff member differs: ' + name)
    return manifest


def pack(source, directory, binding, phase, parents):
    parents_for(phase, parents)
    require(not os.environ.get('GH_TOKEN') and not os.environ.get('GITHUB_TOKEN'),
            'handoff packing must run without an ambient GitHub token')
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    entries = {}
    for name, limit in sorted(phase_members[phase].items()):
        target = directory / name
        target.parent.mkdir(parents=True, exist_ok=True)
        with member_stream(source, name, limit) as incoming, target.open('xb') as outgoing:
            before = os.fstat(incoming.fileno())
            entries[name] = copy_stream(incoming, outgoing, limit)
            after = os.fstat(incoming.fileno())
            require(entries[name]['size'] == before.st_size and
                    (before.st_size, before.st_mtime_ns, before.st_ctime_ns) ==
                    (after.st_size, after.st_mtime_ns, after.st_ctime_ns),
                    'handoff input changed while copying')
    manifest = {'schema': 1, 'binding': binding, 'phase': phase,
                'parents': parents, 'files': entries}
    write_json(directory / 'handoff.json', manifest)
    digest = file_identity(directory / 'handoff.json', metadata_limit)['sha256']
    verify_local(directory, binding, phase, parents, digest)
    return {'manifest_sha256': digest, 'file_count': len(entries)}


def check_zip_directory(stream, size, member_count):
    """Bound central-directory allocation before constructing ZipFile."""
    require(size >= 22, 'ZIP is too short')
    stream.seek(max(0, size - 65557))
    tail = stream.read(65557)
    position = tail.rfind(b'PK\x05\x06')
    require(position >= 0 and position + 22 <= len(tail), 'missing ZIP end record')
    end = struct.unpack_from('<4s4H2LH', tail, position)
    require(position + 22 + end[7] == len(tail) and end[1] == end[2] == 0 and
            end[3] == end[4], 'invalid or multi-volume ZIP directory')
    end_offset = size - len(tail) + position
    count, length, offset = end[4], end[5], end[6]
    directory_end = end_offset
    stream.seek(max(0, end_offset - 20))
    locator_bytes = stream.read(20)
    if count == 0xffff or length == 0xffffffff or offset == 0xffffffff or locator_bytes[:4] == b'PK\x06\x07':
        require(end_offset >= 20 and len(locator_bytes) == 20, 'missing ZIP64 locator')
        locator = struct.unpack('<4sLQL', locator_bytes)
        require(locator[0] == b'PK\x06\x07' and locator[1] == 0 and locator[3] == 1 and
                locator[2] + 56 == end_offset - 20, 'invalid ZIP64 locator')
        stream.seek(locator[2])
        raw = stream.read(56)
        require(len(raw) == 56, 'truncated ZIP64 end record')
        record = struct.unpack('<4sQ2H2L4Q', raw)
        require(record[0] == b'PK\x06\x06' and record[1] == 44 and
                record[4] == record[5] == 0 and record[6] == record[7],
                'invalid ZIP64 end record')
        count, length, offset = record[7], record[8], record[9]
        directory_end = locator[2]
    require(count == member_count and 0 < length <= central_limit and
            offset + length == directory_end, 'ZIP directory exceeds its bounds')
    return offset


def unpack(path, directory, binding, phase, parents,
           expected_zip_sha256, expected_manifest_sha256):
    parents_for(phase, parents)
    digest_value(expected_zip_sha256)
    digest_value(expected_manifest_sha256)
    limit = zip_budget(phase)
    # Authenticate the whole ZIP before parsing or decompressing anything, and
    # use the same no-follow file descriptor for hashing and ZIP operations.
    with regular_stream(path, limit) as stream:
        before = os.fstat(stream.fileno())
        digest = hashlib.sha256()
        size = 0
        while data := stream.read(chunk_size):
            size += len(data)
            require(size <= limit, 'ZIP exceeds its byte budget')
            digest.update(data)
        require(size == before.st_size and digest.hexdigest() == expected_zip_sha256,
                'artifact ZIP digest differs')
        names = set(phase_members[phase])
        central_offset = check_zip_directory(stream, size, len(names) + 1)
        with zipfile.ZipFile(stream) as archive:
            infos = archive.infolist()
            require(len(infos) == len(names) + 1 and archive.start_dir == central_offset and
                    {info.filename for info in infos} == names | {'handoff.json'},
                    'unexpected, duplicate or missing artifact members')
            for info in infos:
                member_limit = metadata_limit if info.filename == 'handoff.json' else phase_members[phase][info.filename]
                kind = stat.S_IFMT(info.external_attr >> 16)
                require(info.orig_filename == info.filename and kind in (0, stat.S_IFREG) and
                        not info.flag_bits & 1 and
                        info.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) and
                        0 <= info.file_size <= member_limit and 0 <= info.compress_size <= limit,
                        'invalid ZIP member type, compression or size')
            raw = archive.read('handoff.json')
            require(hashlib.sha256(raw).hexdigest() == expected_manifest_sha256,
                    'handoff manifest digest differs')
            manifest = check_manifest(strict_json(raw), binding, phase, parents)
            for name in names:
                require(manifest['files'][name]['size'] == archive.getinfo(name).file_size,
                        'manifest and ZIP member size differ')
            directory.mkdir(parents=True, exist_ok=False, mode=0o700)
            for name in sorted(names):
                target = directory / name
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(name) as incoming, target.open('xb') as outgoing:
                    actual = copy_stream(incoming, outgoing, manifest['files'][name]['size'])
                require(actual == manifest['files'][name], 'artifact member digest differs: ' + name)
            with (directory / 'handoff.json').open('xb') as target:
                target.write(raw)
        after = os.fstat(stream.fileno())
        require((before.st_size, before.st_mtime_ns, before.st_ctime_ns) ==
                (after.st_size, after.st_mtime_ns, after.st_ctime_ns), 'ZIP changed during extraction')
    return manifest


def bounded_command(command, output, limit):
    process = subprocess.Popen(command, stdout=subprocess.PIPE)
    try:
        actual = copy_stream(process.stdout, output, limit)
        require(process.wait() == 0, 'artifact API command failed')
        return actual
    finally:
        process.stdout.close()
        if process.poll() is None:
            process.kill()
        process.wait()


def github_json(endpoint):
    output = io.BytesIO()
    bounded_command(['gh', 'api', endpoint], output, metadata_limit)
    return strict_json(output.getvalue())


def release_tag_commit(repository, tag_name):
    require(re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository) and
            re.fullmatch(r'xypm-release-r[1-9][0-9]{0,8}', tag_name),
            'invalid release tag request')
    prefix = 'repos/' + repository + '/git/'
    tag = github_json(prefix + 'ref/tags/' + tag_name)
    require(tag['ref'] == 'refs/tags/' + tag_name, 'release tag identity differs')
    obj = tag['object']
    for _ in range(8):
        require(obj['type'] in ('commit', 'tag') and
                re.fullmatch(r'[0-9a-f]{40}', obj['sha']), 'invalid release tag object')
        if obj['type'] == 'commit':
            return obj['sha']
        obj = github_json(prefix + 'tags/' + obj['sha'])['object']
    raise ValueError('release tag nesting exceeds its budget')


def authorize_release(environment=os.environ):
    repository = environment.get('GITHUB_REPOSITORY', '')
    repository_id = environment.get('GITHUB_REPOSITORY_ID', '')
    owner = environment.get('GITHUB_REPOSITORY_OWNER', '')
    actor = environment.get('GITHUB_ACTOR', '')
    triggering_actor = environment.get('GITHUB_TRIGGERING_ACTOR', '')
    workflow_sha = environment.get('GITHUB_WORKFLOW_SHA', '')
    tag_name = environment.get('XYPM_RELEASE_TAG', '')
    require(environment.get('GITHUB_EVENT_NAME') == 'repository_dispatch' and
            environment.get('XYPM_RELEASE_EVENT_TYPE') == 'xypm-ghcr-release' and
            actor and actor.casefold() == owner.casefold() and
            triggering_actor and triggering_actor.casefold() == owner.casefold(),
            'release dispatch actor or rerun actor is not the repository owner')
    require(re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository) and
            re.fullmatch(r'[1-9][0-9]{0,19}', repository_id) and
            re.fullmatch(r'[0-9a-f]{40}', workflow_sha), 'invalid release repository identity')
    details = github_json('repos/' + repository)
    default_branch = details['default_branch']
    require(details['id'] == int(repository_id) and
            details['full_name'].casefold() == repository.casefold() and
            details['owner']['login'].casefold() == owner.casefold() and
            re.fullmatch(r'[A-Za-z0-9._/-]{1,255}', default_branch) and '..' not in default_branch and
            environment.get('GITHUB_SHA') == workflow_sha and
            environment.get('GITHUB_REF_NAME') == default_branch and
            environment.get('GITHUB_REF') == 'refs/heads/' + default_branch and
            environment.get('GITHUB_WORKFLOW_REF') ==
            repository + '/.github/workflows/xypm_ghcr_release.yml@refs/heads/' + default_branch,
            'release workflow is not the trusted default-branch workflow')
    source_commit = release_tag_commit(repository, tag_name)
    require(source_commit == workflow_sha,
            'release tag must identify the exact trusted default-branch workflow commit')
    return {'status': 'authorized_owner_default_branch_release', 'source_commit': source_commit,
            'tag': tag_name, 'default_branch': default_branch}


def receive(directory, binding, phase, parents, artifact_id,
            expected_zip_sha256, expected_manifest_sha256):
    parents_for(phase, parents)
    require(re.fullmatch(r'[1-9][0-9]{0,19}', artifact_id), 'invalid artifact ID')
    digest_value(expected_zip_sha256)
    digest_value(expected_manifest_sha256)
    prefix = 'repos/' + binding['repository'] + '/actions/'
    endpoint = prefix + 'artifacts/' + artifact_id
    artifact = github_json(endpoint)
    run = artifact['workflow_run']
    require(artifact['id'] == int(artifact_id) and artifact['expired'] is False and
            artifact['name'] == artifact_name(binding, phase) and
            artifact['digest'] == 'sha256:' + expected_zip_sha256 and
            type(artifact['size_in_bytes']) is int and
            22 <= artifact['size_in_bytes'] <= zip_budget(phase) and
            run['id'] == int(binding['run_id']) and
            run['repository_id'] == int(binding['repository_id']) and
            run['head_repository_id'] == int(binding['repository_id']) and
            run['head_sha'] == binding['workflow_sha'], 'artifact API identity differs')
    current = github_json(prefix + 'runs/' + binding['run_id'])
    require(current['id'] == int(binding['run_id']) and
            current['run_attempt'] == int(binding['run_attempt']) and
            current['event'] == 'repository_dispatch' and
            current['head_sha'] == binding['workflow_sha'] and
            current['repository']['id'] == int(binding['repository_id']) and
            current['head_repository']['id'] == int(binding['repository_id']) and
            current['path'] == '.github/workflows/xypm_ghcr_release.yml',
            'workflow run API identity differs')
    directory.parent.mkdir(parents=True, exist_ok=True)
    zip_path = directory.with_name(directory.name + '.zip')
    with zip_path.open('xb') as output:
        actual = bounded_command(['gh', 'api', endpoint + '/zip'], output, artifact['size_in_bytes'])
    require(actual == {'size': artifact['size_in_bytes'], 'sha256': expected_zip_sha256},
            'artifact download differs')
    result = unpack(zip_path, directory, binding, phase, parents,
                    expected_zip_sha256, expected_manifest_sha256)
    zip_path.unlink()
    return result


def transfer_inputs(phase, environment=os.environ):
    prefix = 'EXPECTED_' + phase.upper() + '_'
    return {key: environment.get(prefix + variable, '') for key, variable in (
        ('artifact_id', 'ID'), ('expected_zip_sha256', 'ZIP_SHA256'),
        ('expected_manifest_sha256', 'MANIFEST_SHA256'))}


def expected_parents(phase, environment=os.environ):
    return parents_for(phase, {parent: environment.get(
        'EXPECTED_' + parent.upper() + '_MANIFEST_SHA256', '')
        for parent in phase_parents[phase]})


def receive_phase(root, binding, phase):
    return receive(root / phase, binding, phase, expected_parents(phase), **transfer_inputs(phase))


def verify_phase(root, binding, phase):
    return verify_local(root / phase, binding, phase, expected_parents(phase),
                        transfer_inputs(phase)['expected_manifest_sha256'])


def verify_candidate(directory, binding):
    # The producer's validator reads the SDK tar as data and proves its complete
    # inventory; only read-only consumers extract it or execute SDK programs.
    from build_xypm_ghcr_candidate import verify_bundle
    verify_bundle(directory, binding['source_commit'])
    profile = read_json(directory / 'profile.json')
    require(profile['id'] == profile_id and profile['runtime_family'] == 'glibc',
            'unexpected release profile')
    revision = int(binding['tag'].removeprefix('xypm-release-r'))
    versions = {}
    for port in ports:
        checked = verify_package(directory / (port + '.xpk'), profile)
        manifest = checked['manifest']
        require(manifest['id'] == 'thirdparty.' + port and
                manifest['revision'] == revision and not manifest['runtime_dependencies'] and
                re.fullmatch(r'[0-9][0-9A-Za-z.-]{0,58}', manifest['upstream_version']),
                'package identity or release revision differs')
        versions[port] = f'{manifest["upstream_version"]}-r{revision}-glibc-four-ports-v1'
    return versions


def stage_receipt(staged, candidate, binding, candidate_sha256):
    return {'schema': 1, 'status': 'staged_immutable_candidates',
            'source_commit': binding['source_commit'],
            'candidate_manifest_sha256': candidate_sha256,
            'sources_sha256': file_identity(candidate / 'sources.tar.gz', source_limit)['sha256'],
            'files': {name: file_identity(staged / name, metadata_limit)
                      for name in ('catalog.json', 'stable.json', 'versions.json', 'network.json')}}


def verify_staged(staged, candidate, binding, candidate_sha256):
    from xypm_ghcr_catalog import load_catalog
    import release_xypm_ghcr as release
    versions = verify_candidate(candidate, binding)
    catalog = load_catalog(staged / 'catalog.json')
    stable = load_catalog(staged / 'stable.json')
    owner = binding['repository'].split('/')[0].lower()
    require(set(catalog['packages']) == set(ports) and
            catalog['ca_sha256'] == file_identity(candidate / 'ca.bin', metadata_limit)['sha256'] and
            read_json(staged / 'versions.json') == versions, 'staged catalog or versions differ')
    for port in ports:
        entry = catalog['packages'][port]
        require(set(entry) == {'repository', 'manifest_sha256', 'xpk_sha256'} and
                entry['repository'] == owner + '/xypm-' + port and
                entry['xpk_sha256'] == file_identity(candidate / (port + '.xpk'), MAX_ARCHIVE)['sha256'],
                'staged package or repository differs')
    expected_stable = {**catalog, 'packages': {
        name: {'repository': entry['repository'], 'channel': release.CHANNEL}
        for name, entry in catalog['packages'].items()}}
    require(stable == expected_stable, 'stable channel does not describe the staged repositories')
    rules = [{'cidr': address + '/32', 'protocol': 'tcp', 'ports': [443, 443]}
             for address in sorted({catalog['registry_ip'], catalog['blob_ip']})]
    require(read_json(staged / 'network.json') == {
        'revision': 2, 'pci_instance': 41, 'resolver': '10.0.2.2', 'egress': rules},
        'acceptance network differs from the staged catalog')
    require(read_json(staged / 'stage-receipt.json') ==
            stage_receipt(staged, candidate, binding, candidate_sha256),
            'staging receipt does not bind its inputs and outputs')
    return catalog


def verify_tag(binding):
    require(release_tag_commit(binding['repository'], binding['tag']) == binding['source_commit'],
            'release tag moved to another source')


@contextmanager
def registry_session():
    # A fresh credential file is never in the uploaded payload. Remove the
    # API token before starting ORAS so no received program can inherit it.
    token = os.environ.pop('GH_TOKEN', '')
    require(token and not os.environ.get('GITHUB_TOKEN'), 'one scoped publication token is required')
    actor = os.environ.get('GITHUB_ACTOR', '')
    require(bool(actor), 'missing registry actor')
    with tempfile.TemporaryDirectory(prefix='xos_xypm_registry_') as folder:
        configuration = Path(folder) / 'auth.json'
        descriptor = os.open(configuration, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(descriptor, 'w') as stream:
            json.dump({'auths': {}}, stream)
        subprocess.run(['oras', 'login', 'ghcr.io', '--username', actor, '--password-stdin',
                        '--registry-config', str(configuration)], input=(token + '\n').encode(), check=True)
        yield configuration


def stage(directory, binding):
    import release_xypm_ghcr as release
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    receive_phase(directory, binding, 'candidate')
    candidate = directory / 'candidate'
    verify_candidate(candidate, binding)
    verify_tag(binding)
    produced = directory / 'produced'
    with registry_session() as configuration:
        release.stage(argparse.Namespace(
            bundle=candidate, output=produced,
            owner=binding['repository'].split('/')[0].lower(),
            source_url='https://github.com/' + binding['repository'],
            ca_generation=20261129, registry_config=configuration))
    parent = transfer_inputs('candidate')['expected_manifest_sha256']
    write_json(produced / 'stage-receipt.json', stage_receipt(produced, candidate, binding, parent))
    verify_staged(produced, candidate, binding, parent)
    return pack(produced, directory / 'transfer', binding, 'staged', {'candidate': parent})


def qualification_receipt(directory, binding, parents, catalog_system, stable_system):
    return {'schema': 1, 'status': 'qualified_candidates_and_prebuilt_channel',
            'source_commit': binding['source_commit'], 'parents': parents,
            'catalog_system': catalog_system['binding'], 'stable_system': stable_system['binding'],
            'report_sha256': file_identity(directory / 'qualify-report.json', metadata_limit)['sha256']}


def verify_qualified(qualified, candidate, staged, binding, parents):
    from build_xypm_ghcr_candidate import verify_guest_report, verify_system_archive
    from xypm_ghcr_catalog import header, load_catalog
    parents_for('qualified', parents)
    catalog = verify_staged(staged, candidate, binding, parents['candidate'])
    systems = {}
    for kind in ('catalog', 'stable'):
        system = verify_system_archive(qualified / (kind + '-system.tar'), binding['source_commit'])
        manifest_path = qualified / (kind + '-manifest.json')
        image_path = qualified / (kind + '.iso')
        manifest = read_json(manifest_path)
        pins = load_catalog(staged / (kind + '.json'))
        require(manifest == system['manifest'] and
                file_identity(manifest_path, metadata_limit)['sha256'] == system['binding']['manifest_sha256'] and
                file_identity(image_path, image_limit)['sha256'] == system['binding']['image_sha256'],
                'qualified image, system archive or manifest differ')
        require(manifest.get('xypm_ghcr_catalog') == pins and
                manifest.get('xypm_ghcr_catalog_sha256') ==
                file_identity(staged / (kind + '.json'), metadata_limit)['sha256'] and
                manifest.get('xypm_ghcr_catalog_header') == 'xypm_ghcr_catalog.hpp' and
                system['binding']['artifacts'].get('xypm_ghcr_catalog.hpp') ==
                hashlib.sha256(header(pins).encode()).hexdigest(),
                'qualified system does not contain the staged catalog')
        systems[kind] = system
    report = verify_guest_report(qualified / 'qualify-report.json', candidate,
                                 qualified / 'catalog-manifest.json', binding['source_commit'])
    require(report['catalog_sha256'] == file_identity(staged / 'catalog.json', metadata_limit)['sha256'] and
            report['packages'] == {name: {**pins, 'installed': True, 'cold_boot_verified': True}
                                   for name, pins in catalog['packages'].items()},
            'qualified report does not describe the staged candidates')
    require(read_json(qualified / 'qualification-receipt.json') ==
            qualification_receipt(qualified, binding, parents, systems['catalog'], systems['stable']),
            'qualification receipt or parent identities differ')
    return {'report': report, **systems}


def copy_member(source, target, limit):
    with regular_stream(source, limit) as incoming, target.open('xb') as outgoing:
        actual = copy_stream(incoming, outgoing, limit)
    require(actual == file_identity(source, limit), 'qualification input changed while copying')


def qualify(inputs, catalog_system, stable_system, report, directory, binding):
    from build_xypm_ghcr_candidate import pack_system, verify_system_archive
    require(not os.environ.get('GH_TOKEN') and not os.environ.get('GITHUB_TOKEN'),
            'qualification must run without an ambient GitHub token')
    for phase in ('candidate', 'staged'):
        verify_phase(inputs, binding, phase)
    parents = expected_parents('qualified')
    verify_staged(inputs / 'staged', inputs / 'candidate', binding, parents['candidate'])
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    produced = directory / 'produced'
    produced.mkdir(mode=0o700)
    copy_member(report, produced / 'qualify-report.json', metadata_limit)
    systems = {}
    for kind, system in (('catalog', catalog_system), ('stable', stable_system)):
        archive = produced / (kind + '-system.tar')
        pack_system(system, archive, binding['source_commit'])
        systems[kind] = verify_system_archive(archive, binding['source_commit'])
        copy_member(system / 'manifest.json', produced / (kind + '-manifest.json'), metadata_limit)
        copy_member(system / 'xos-install.iso', produced / (kind + '.iso'), image_limit)
    write_json(produced / 'qualification-receipt.json', qualification_receipt(
        produced, binding, parents, systems['catalog'], systems['stable']))
    verify_qualified(produced, inputs / 'candidate', inputs / 'staged', binding, parents)
    # A changed input cannot silently acquire a new producer identity.
    for phase in ('candidate', 'staged'):
        verify_phase(inputs, binding, phase)
    return pack(produced, directory / 'transfer', binding, 'qualified', parents)


def promotion_receipt(staged, qualified, binding, parents):
    return {'schema': 1, 'status': 'promoted_verified_versions_and_channel',
            'source_commit': binding['source_commit'], 'parents': parents,
            'catalog_sha256': file_identity(staged / 'catalog.json', metadata_limit)['sha256'],
            'versions_sha256': file_identity(staged / 'versions.json', metadata_limit)['sha256'],
            'stable_iso_sha256': file_identity(qualified / 'stable.iso', image_limit)['sha256']}


def verify_promoted(promoted, staged, qualified, binding, parents):
    parents_for('promoted', parents)
    require(read_json(promoted / 'promotion-receipt.json') ==
            promotion_receipt(staged, qualified, binding, parents),
            'promotion receipt does not bind the qualified channel and image')


def promote(directory, binding):
    import release_xypm_ghcr as release
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    for phase in ('candidate', 'staged', 'qualified'):
        receive_phase(directory, binding, phase)
    parents = expected_parents('promoted')
    candidate, staged, qualified = (directory / phase for phase in ('candidate', 'staged', 'qualified'))
    verify_qualified(qualified, candidate, staged, binding,
                     {name: parents[name] for name in phase_parents['qualified']})
    verify_tag(binding)
    with registry_session() as configuration:
        release.promote(argparse.Namespace(
            bundle=candidate, output=staged, report=qualified / 'qualify-report.json',
            image=qualified / 'catalog.iso', registry_config=configuration))
    for phase in ('candidate', 'staged', 'qualified'):
        verify_phase(directory, binding, phase)
    produced = directory / 'produced'
    produced.mkdir(mode=0o700)
    write_json(produced / 'promotion-receipt.json', promotion_receipt(staged, qualified, binding, parents))
    return pack(produced, directory / 'transfer', binding, 'promoted', parents)


def receive_required(directory, binding, role):
    require(role in ('qualify', 'smoke'), 'unexpected read-only receiver role')
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    phases = ('candidate', 'staged') if role == 'qualify' else ('candidate', 'staged', 'qualified', 'promoted')
    for phase in phases:
        receive_phase(directory, binding, phase)
    verify_staged(directory / 'staged', directory / 'candidate', binding,
                  expected_parents('staged')['candidate'])
    if role == 'smoke':
        verify_qualified(directory / 'qualified', directory / 'candidate', directory / 'staged',
                         binding, expected_parents('qualified'))
        verify_promoted(directory / 'promoted', directory / 'staged', directory / 'qualified',
                        binding, expected_parents('promoted'))
    return {'status': 'verified_inert_' + role + '_inputs'}


def verify_smoke(inputs, system, report_path, binding):
    from build_xypm_ghcr_candidate import verify_system
    require(not os.environ.get('GH_TOKEN') and not os.environ.get('GITHUB_TOKEN'),
            'smoke verification must run without an ambient GitHub token')
    for phase in phase_members:
        verify_phase(inputs, binding, phase)
    qualified = verify_qualified(inputs / 'qualified', inputs / 'candidate', inputs / 'staged',
                                 binding, expected_parents('qualified'))
    verify_promoted(inputs / 'promoted', inputs / 'staged', inputs / 'qualified',
                    binding, expected_parents('promoted'))
    stable = qualified['stable']['binding']
    system_identity = {key: stable[key] for key in ('manifest_sha256', 'build_id', 'image_sha256', 'artifacts')}
    require(verify_system(system) == system_identity, 'smoke rebuilt or changed the qualified stable image')
    before = qualified['report']['inputs_before']
    expected = {**before, 'system': system_identity,
                'catalog_sha256': file_identity(inputs / 'staged/stable.json', metadata_limit)['sha256'],
                'expected_catalog_sha256': file_identity(inputs / 'staged/catalog.json', metadata_limit)['sha256']}
    report = read_json(report_path)
    require(report.get('status') == 'passed' and report.get('inputs_before') == expected ==
            report.get('inputs_after') and report.get('full_lifecycle') is False and
            report.get('qualification_scope') == 'named_install_and_cold_read' and
            report.get('lifecycle') == {}, 'smoke input binding or execution scope differs')
    candidate = before['candidate']['files']
    require(report.get('image_sha256') == stable['image_sha256'] and
            report.get('profile') == profile_id and
            report.get('profile_sha256') == candidate['profile.json'] and
            report.get('xypm_sha256') == candidate['xypm.elf'] and
            report.get('ca_sha256') == candidate['ca.bin'] and
            report.get('catalog_sha256') == expected['catalog_sha256'] and
            report.get('packages') == {'zstd': qualified['report']['packages']['zstd']},
            'smoke did not cold-read the promoted zstd on the same stable image')
    return {'status': 'passed_same_prebuilt_channel_image'}


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('authorize-release')
    candidate = commands.add_parser('pack-candidate')
    candidate.add_argument('--source', type=Path, required=True)
    candidate.add_argument('--directory', type=Path, required=True)
    for command in ('stage', 'promote'):
        commands.add_parser(command).add_argument('--directory', type=Path, required=True)
    receiver = commands.add_parser('receive-required')
    receiver.add_argument('--role', choices=('qualify', 'smoke'), required=True)
    receiver.add_argument('--directory', type=Path, required=True)
    qualifier = commands.add_parser('qualify')
    for argument in ('inputs', 'catalog-system', 'stable-system', 'report', 'directory'):
        qualifier.add_argument('--' + argument, type=Path, required=True)
    smoke = commands.add_parser('verify-smoke')
    for argument in ('inputs', 'system', 'report'):
        smoke.add_argument('--' + argument, type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'authorize-release':
        result = authorize_release()
    else:
        binding = context()
        if args.command == 'pack-candidate':
            verify_candidate(args.source, binding)
            result = pack(args.source, args.directory, binding, 'candidate', {})
            verify_candidate(args.directory, binding)
        elif args.command == 'stage':
            result = stage(args.directory, binding)
        elif args.command == 'promote':
            result = promote(args.directory, binding)
        elif args.command == 'receive-required':
            result = receive_required(args.directory, binding, args.role)
        elif args.command == 'qualify':
            result = qualify(args.inputs, args.catalog_system, args.stable_system,
                             args.report, args.directory, binding)
        else:
            result = verify_smoke(args.inputs, args.system, args.report, binding)
    if os.environ.get('GITHUB_OUTPUT'):
        with open(os.environ['GITHUB_OUTPUT'], 'a') as output:
            for key in ('manifest_sha256', 'source_commit', 'tag', 'default_branch'):
                if key in result:
                    output.write(key + '=' + result[key] + '\n')
    print(json.dumps(result, sort_keys=True))


if __name__ == '__main__':
    main()
