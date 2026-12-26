#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Transfer a qualified SDK between read-only and publishing Actions jobs.

The ZIP digest and manifest digest must come from this run's job outputs, never
from the received files. No code, launcher, source tree or SDK is executed here.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import zipfile

from recover_glibc_sdk_release import (asset_names, gh_json, publish,
                                     release_snapshot, require, sha, tag_commit,
                                     verify_downloaded, verify_qualification)


metadata_limit = 2 * 1024 * 1024
archive_limit = 8 * 1024 ** 3
zip_limit = 2 * archive_limit + 16 * metadata_limit
central_limit = 64 * 1024
chunk_size = 1024 * 1024


def zip_digest(path):
    # A transfer contains two archives; its bound is deliberately independent
    # of the qualifier's per-archive hash budget.
    descriptor = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        before = os.fstat(descriptor)
        require(stat.S_ISREG(before.st_mode) and 22 <= before.st_size <= zip_limit,
                'invalid ZIP type or size')
        digest = hashlib.sha256()
        position = 0
        while position < before.st_size:
            data = os.pread(descriptor, min(chunk_size, before.st_size - position), position)
            require(bool(data), 'ZIP changed while hashing')
            digest.update(data)
            position += len(data)
        after = os.fstat(descriptor)
        require((before.st_size, before.st_mtime_ns, before.st_ctime_ns) ==
                (after.st_size, after.st_mtime_ns, after.st_ctime_ns), 'ZIP changed while hashing')
        return digest.hexdigest()
    finally:
        os.close(descriptor)


def digest_value(value):
    require(isinstance(value, str) and re.fullmatch(r'[0-9a-f]{64}', value),
            'expected an independent SHA-256 digest')
    return value


def context(environment=os.environ):
    result = {key: environment.get(variable, '') for key, variable in (
        ('repository', 'GITHUB_REPOSITORY'), ('repository_id', 'GITHUB_REPOSITORY_ID'),
        ('run_id', 'GITHUB_RUN_ID'), ('run_attempt', 'GITHUB_RUN_ATTEMPT'),
        ('source_commit', 'GITHUB_SHA'), ('workflow_sha', 'GITHUB_WORKFLOW_SHA'),
        ('tag', 'RELEASE_TAG'), ('mode', 'RELEASE_MODE'))}
    # PR test runs execute a merge commit; the API identifies their head commit.
    # workflow_dispatch uses GITHUB_SHA for both identities.
    result['head_commit'] = environment.get('XOS_WORKFLOW_HEAD_SHA', result['source_commit'])
    result['head_repository_id'] = environment.get('XOS_WORKFLOW_HEAD_REPOSITORY_ID', result['repository_id'])
    require(re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', result['repository']),
            'invalid repository')
    for key in ('repository_id', 'head_repository_id', 'run_id', 'run_attempt'):
        require(re.fullmatch(r'[1-9][0-9]{0,19}', result[key]), 'invalid run identity: ' + key)
    for key in ('source_commit', 'workflow_sha', 'head_commit'):
        require(re.fullmatch(r'[0-9a-f]{40}', result[key]), 'invalid commit: ' + key)
    asset_names(result['tag'])
    require(result['mode'] in ('fresh', 'recover'), 'invalid release mode')
    return result


def payload_names(binding):
    names = {'assets/' + name for name in asset_names(binding['tag'])}
    return names | ({'release-notes.md'} if binding['mode'] == 'fresh' else
                    {'download-receipt.json', 'recovery-qualification.json'})


def byte_limit(name):
    return archive_limit if name.endswith('.tar.zst') else metadata_limit


def read_json(path):
    require(path.stat().st_size <= metadata_limit, 'oversized JSON metadata')
    return json.loads(path.read_text())


def regular_file(root, name):
    path = root
    for component in Path(name).parts:
        path = path / component
        require(not path.is_symlink(), 'symlink in handoff input: ' + name)
    require(path.is_file() and path.stat().st_size <= byte_limit(name),
            'invalid handoff file type or size: ' + name)
    return path


def validate_payload(directory, binding):
    """Verify content semantics again, without building or executing consumers."""
    names = payload_names(binding)
    for name in names:
        regular_file(directory, name)
    if binding['mode'] == 'fresh':
        state = {'tag': binding['tag'], 'source_commit': binding['source_commit'],
                 'release': {'assets': [
                     {'name': name, 'size': (directory / 'assets' / name).stat().st_size,
                      'digest': 'sha256:' + sha(directory / 'assets' / name)}
                     for name in sorted(asset_names(binding['tag']))]}}
        verify_downloaded(directory, state)
        (directory / 'release-notes.md').read_text()
        return
    state = read_json(directory / 'download-receipt.json')
    proof = read_json(directory / 'recovery-qualification.json')
    require(state['schema'] == 1 and state['repository'] == binding['repository'] and
            state['tag'] == binding['tag'] and
            state['validation_commit'] == binding['source_commit'],
            'recovery receipt is for another repository, tag or workflow')
    require(re.fullmatch(r'[0-9a-f]{40}', state['source_commit']), 'invalid original source')
    require(release_snapshot(state['release'], state['tag']) == state['release'],
            'invalid original release snapshot')
    require(proof['schema'] == 1 and proof['status'] == 'passed' and
            proof['release_id'] == state['release']['id'] and
            proof['source_commit'] == state['source_commit'] and
            proof['validation_commit'] == state['validation_commit'] and
            proof['download_receipt_sha256'] == sha(directory / 'download-receipt.json') and
            proof['original_qualification_sha256'] == sha(directory / 'assets/qualification.json'),
            'recovery proof does not bind the original assets')
    package = verify_downloaded(directory, state)
    verify_qualification(proof['qualification'], package)


def copy_stream(source, target, limit):
    digest = hashlib.sha256()
    size = 0
    while data := source.read(chunk_size):
        size += len(data)
        require(size <= limit, 'handoff stream exceeds its byte budget')
        digest.update(data)
        target.write(data)
    return {'size': size, 'sha256': digest.hexdigest()}


def pack(source, directory, binding):
    require(not os.environ.get('GH_TOKEN') and not os.environ.get('GITHUB_TOKEN'),
            'handoff packing must run without a GitHub token')
    directory.mkdir(parents=True, exist_ok=False, mode=0o700)
    entries = {}
    for name in sorted(payload_names(binding)):
        original = name.removeprefix('assets/') if binding['mode'] == 'fresh' else name
        path = regular_file(source, original)
        target = directory / name
        target.parent.mkdir(parents=True, exist_ok=True)
        with path.open('rb') as incoming, target.open('xb') as outgoing:
            entries[name] = copy_stream(incoming, outgoing, byte_limit(name))
    validate_payload(directory, binding)
    manifest = directory / 'handoff.json'
    manifest.write_text(json.dumps({'schema': 1, 'binding': binding, 'files': entries},
                                   sort_keys=True, indent=2) + '\n')
    return {'manifest_sha256': sha(manifest), 'files': len(entries)}


def check_zip_directory(path):
    """Bound central-directory allocation before ZipFile parses untrusted bytes.

    ZIP64 is needed for large SDKs; multi-volume and extensible directory records
    are not part of this deliberately small transfer format.
    """
    size = path.stat().st_size
    require(22 <= size <= zip_limit, 'invalid ZIP size')
    with path.open('rb') as stream:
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
            require(end_offset >= 20, 'missing ZIP64 locator')
            locator = struct.unpack('<4sLQL', locator_bytes)
            require(locator[0] == b'PK\x06\x07' and locator[1] == 0 and locator[3] == 1 and
                    locator[2] + 56 == end_offset - 20, 'invalid ZIP64 locator')
            stream.seek(locator[2])
            record = struct.unpack('<4sQ2H2L4Q', stream.read(56))
            require(record[0] == b'PK\x06\x06' and record[1] == 44 and
                    record[4] == record[5] == 0 and record[6] == record[7],
                    'invalid ZIP64 end record')
            count, length, offset = record[7], record[8], record[9]
            directory_end = locator[2]
        require(1 <= count <= 8 and 0 < length <= central_limit and
                offset + length == directory_end, 'ZIP directory exceeds its bounds')
        return count, offset


def unpack(path, directory, binding, expected_zip_sha256, expected_manifest_sha256):
    digest_value(expected_zip_sha256)
    digest_value(expected_manifest_sha256)
    # This check precedes all ZIP parsing, decompression and extraction.
    require(zip_digest(path) == expected_zip_sha256, 'artifact ZIP digest differs')
    count, central_offset = check_zip_directory(path)
    names = payload_names(binding)
    with zipfile.ZipFile(path) as archive:
        infos = archive.infolist()
        require(len(infos) == count and archive.start_dir == central_offset and
                len(infos) == len(names) + 1 and
                {info.filename for info in infos} == names | {'handoff.json'},
                'unexpected, duplicate or missing artifact members')
        for info in infos:
            kind = stat.S_IFMT(info.external_attr >> 16)
            require(info.orig_filename == info.filename and kind in (0, stat.S_IFREG) and
                    not info.flag_bits & 1 and
                    info.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) and
                    0 <= info.file_size <= byte_limit(info.filename) and
                    0 <= info.compress_size <= zip_limit,
                    'invalid ZIP member type, compression or size')
        raw = archive.read('handoff.json')
        require(hashlib.sha256(raw).hexdigest() == expected_manifest_sha256,
                'handoff manifest digest differs')
        manifest = json.loads(raw)
        require(manifest['schema'] == 1 and manifest['binding'] == binding and
                set(manifest['files']) == names, 'handoff belongs to another run or has other files')
        for name in names:
            entry = manifest['files'][name]
            require(set(entry) == {'size', 'sha256'} and type(entry['size']) is int and
                    entry['size'] == archive.getinfo(name).file_size, 'manifest size differs')
            digest_value(entry['sha256'])
        # Only exact, authenticated member names reach filesystem operations.
        directory.mkdir(parents=True, exist_ok=False, mode=0o700)
        for name in sorted(names):
            target = directory / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(name) as incoming, target.open('xb') as outgoing:
                actual = copy_stream(incoming, outgoing, manifest['files'][name]['size'])
            require(actual == manifest['files'][name], 'artifact member digest differs: ' + name)
    validate_payload(directory, binding)


def receive(directory, binding, artifact_id, expected_zip_sha256, expected_manifest_sha256):
    require(re.fullmatch(r'[1-9][0-9]{0,19}', artifact_id), 'invalid artifact ID')
    digest_value(expected_zip_sha256)
    digest_value(expected_manifest_sha256)
    endpoint = 'repos/' + binding['repository'] + '/actions/artifacts/' + artifact_id
    artifact = gh_json(endpoint)
    run = artifact['workflow_run']
    require(artifact['id'] == int(artifact_id) and artifact['expired'] is False and
            artifact['name'] == 'sdk-handoff-' + binding['run_id'] + '-' + binding['run_attempt'] and
            artifact['digest'] == 'sha256:' + expected_zip_sha256 and
            type(artifact['size_in_bytes']) is int and 22 <= artifact['size_in_bytes'] <= zip_limit and
            run['id'] == int(binding['run_id']) and
            run['repository_id'] == int(binding['repository_id']) and
            run['head_repository_id'] == int(binding['head_repository_id']) and
            run['head_sha'] == binding['head_commit'], 'artifact API identity differs')
    directory.parent.mkdir(parents=True, exist_ok=True)
    zip_path = directory.with_name(directory.name + '.zip')
    with zip_path.open('xb') as output:
        process = subprocess.Popen(['gh', 'api', endpoint + '/zip'], stdout=subprocess.PIPE)
        try:
            actual = copy_stream(process.stdout, output, artifact['size_in_bytes'])
            require(process.wait() == 0 and actual == {
                'size': artifact['size_in_bytes'], 'sha256': expected_zip_sha256},
                'artifact download failed or differs')
        finally:
            process.stdout.close()
            if process.poll() is None:
                process.kill()
            process.wait()
    unpack(zip_path, directory, binding, expected_zip_sha256, expected_manifest_sha256)
    zip_path.unlink()


def preflight(binding):
    repository, tag = binding['repository'], binding['tag']
    refs = gh_json('repos/' + repository + '/git/matching-refs/tags/' + tag)
    require(not any(ref['ref'] == 'refs/tags/' + tag for ref in refs), 'tag already exists')
    # Slurp keeps paginated release lists one JSON value. No release is replaced.
    pages = gh_json('repos/' + repository + '/releases', '--paginate', '--slurp')
    require(not any(release['tag_name'] == tag for page in pages for release in page),
            'release already exists')


def publish_fresh(directory, binding):
    validate_payload(directory, binding)
    preflight(binding)
    repository, tag = binding['repository'], binding['tag']
    gh_json('repos/' + repository + '/git/refs', '--method', 'POST',
            '-f', 'ref=refs/tags/' + tag, '-f', 'sha=' + binding['source_commit'])
    subprocess.run(['gh', 'release', 'create', tag, '--repo', repository, '--verify-tag',
                    '--target', binding['source_commit'], '--draft', '--prerelease', '--latest=false',
                    '--title', tag, '--notes-file', str(directory / 'release-notes.md'),
                    *[str(directory / 'assets' / name) for name in sorted(asset_names(tag))]], check=True)
    candidate = gh_json('repos/' + repository + '/releases', '--paginate',
                        '--jq', '.[] | select(.tag_name == ' + json.dumps(tag) + ')')
    captured = release_snapshot(candidate, tag)
    state = {'tag': tag, 'source_commit': binding['source_commit'], 'release': captured}
    verify_downloaded(directory, state)
    require(tag_commit(repository, tag) == binding['source_commit'], 'uploaded tag differs')
    endpoint = 'repos/' + repository + '/releases/' + str(captured['id'])
    require(release_snapshot(gh_json(endpoint), tag) == captured, 'draft changed before publication')
    released = gh_json(endpoint, '--method', 'PATCH', '-F', 'draft=false',
                       '-F', 'prerelease=true', '-f', 'make_latest=false')
    require(release_snapshot(released, tag, draft=False) == {**captured, 'draft': False} and
            tag_commit(repository, tag) == binding['source_commit'],
            'published release, assets or tag differ')
    return {'status': 'published_qualified_prerelease', 'url': released['html_url']}


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    sub = parser.add_subparsers(dest='command', required=True)
    sub.add_parser('preflight')
    pack_parser = sub.add_parser('pack')
    pack_parser.add_argument('--source', type=Path, required=True)
    pack_parser.add_argument('--directory', type=Path, required=True)
    for command in ('receive', 'receive-and-publish'):
        receiver = sub.add_parser(command)
        receiver.add_argument('--directory', type=Path, required=True)
        receiver.add_argument('--artifact-id', required=True)
        receiver.add_argument('--artifact-sha256', required=True)
        receiver.add_argument('--manifest-sha256', required=True)
    args = parser.parse_args()
    binding = context()
    if args.command == 'preflight':
        preflight(binding)
        result = {'status': 'tag_and_release_available'}
    elif args.command == 'pack':
        result = pack(args.source, args.directory, binding)
    else:
        receive(args.directory, binding, args.artifact_id,
                args.artifact_sha256, args.manifest_sha256)
        if args.command == 'receive':
            result = {'status': 'verified_inert_handoff'}
        elif binding['mode'] == 'fresh':
            result = publish_fresh(args.directory, binding)
        else:
            # Existing-release recovery keeps its original source identity,
            # receipt, assets and exact remote snapshot; only validation is new.
            publish(args.directory)
            return
    print(json.dumps(result, sort_keys=True))


if __name__ == '__main__':
    main()
