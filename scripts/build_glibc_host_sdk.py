#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Rebuild, package and independently qualify a glibc host SDK on Linux x86-64."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request

from package_glibc_host_sdk import LOCK, ROOT, source_snapshot, tree
from archive_member_map import stream_digest
from host_archive import (digest_value, extract_verified_tar, host_environment,
                          read_json, real_directory, verified_snapshot)


def sha(path):
    return stream_digest(path)


def load(path):
    return read_json(path)


def run(command, *, cwd=None):
    print('+ ' + ' '.join(map(str, command)), flush=True)
    subprocess.run(list(map(str, command)), cwd=cwd, check=True)


def download(url, destination, expected):
    with urllib.request.urlopen(url, timeout=120) as response, destination.open('xb') as output:
        shutil.copyfileobj(response, output)
    if sha(destination) != expected:
        raise ValueError('download SHA-256 mismatch: ' + destination.name)


def consumer_command(sdk, consumer):
    """The repository controls isolation; the candidate launcher is never run."""
    executable = shutil.which('bwrap', path=os.defpath)
    if not executable:
        raise ValueError('trusted host bubblewrap is required for SDK qualification')
    real_directory(sdk / 'rootfs')
    real_directory(consumer)
    return [executable, '--die-with-parent', '--new-session',
            '--unshare-user', '--unshare-pid', '--unshare-net', '--unshare-ipc', '--unshare-uts',
            '--cap-drop', 'ALL', '--ro-bind', str(sdk / 'rootfs'), '/',
            '--dev', '/dev', '--proc', '/proc', '--tmpfs', '/tmp',
            '--bind', str(consumer), '/work', '--chdir', '/work', '--dir', '/tmp/xos-home',
            '--clearenv', '--setenv', 'HOME', '/tmp/xos-home', '--setenv', 'LANG', 'C.UTF-8',
            '--setenv', 'TERM', 'dumb', '--setenv', 'TMPDIR', '/tmp',
            '--setenv', 'PATH', '/opt/xos/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin',
            '--setenv', 'XOS_SDK', '/opt/xos/glibc/sdk/sysroot',
            '--setenv', 'XOS_APP_KIT', '/opt/xos/glibc',
            '--setenv', 'XOS_LEGACY_NEWLIB_SDK', '/opt/xos/legacy/newlib/sdk',
            '--setenv', 'XOS_SDK_ROOT', '/opt/xos', '/opt/xos/bin/xos-sdk-smoke']


def qualify_archive(output, *, expected_archive_sha256, expected_source_archive_sha256,
                    expected_source_commit):
    """Authenticate external identities before parsing or running candidate code.

    The three expected values come from the trusted producer or independently
    authenticated release receipt, never from this candidate's package.json.
    """
    digest_value(expected_archive_sha256, 'binary archive SHA-256')
    digest_value(expected_source_archive_sha256, 'source archive SHA-256')
    if (not isinstance(expected_source_commit, str) or
            re.fullmatch(r'[0-9a-f]{40}', expected_source_commit) is None):
        raise ValueError('invalid independent source commit')
    package = load(output / 'package.json')
    tag = package.get('tag', '')
    if re.fullmatch(r'xos-sdk-glibc-preview-[0-9]+', tag) is None:
        raise ValueError('invalid SDK package tag')
    if package['source_commit'] != expected_source_commit:
        raise ValueError('package source differs from the independent source commit')
    inputs = (('archive', tag + '-linux-x86_64.tar.zst', expected_archive_sha256),
              ('source_archive', tag + '-sources.tar.zst', expected_source_archive_sha256))
    for field, name, expected in inputs:
        asset = package[field]
        if asset != {'name': name, 'sha256': expected}:
            raise ValueError('package archive differs from the independent trust input: ' + field)
    with tempfile.TemporaryDirectory(prefix='.sdk-consumer-', dir=output.parent) as temporary:
        check = Path(temporary)
        # Authenticate both immutable snapshots before any tar parser or SDK
        # process. Neither path replacement nor in-place mutation can change
        # the exact bytes later extracted.
        for field, name, expected in inputs:
            verified_snapshot(output / name, check / name, expected)
        # The authenticated base Preview 2 Linux host has two inherited
        # regular files with literal backslashes in their names. Trust only
        # the repository's exact path and byte lock, not the candidate manifest.
        inherited = load(LOCK)['literal_backslash_files']
        sdk = extract_verified_tar(check / package['archive']['name'], check,
                                   tag + '-linux-x86_64', compression='zstd',
                                   literal_backslash_files=inherited if sys.platform == 'linux' else None)
        if tree(sdk, exclude=('file-manifest.json',)) != load(sdk / 'file-manifest.json'):
            raise ValueError('fresh extraction differs from the packaged file manifest')
        consumer = check / 'consumer'
        consumer.mkdir()
        # No credentials, inherited descriptors, host root/HOME, host /proc,
        # network or candidate outer launcher crosses this boundary. Failure to
        # establish namespaces is fatal; there is no unsandboxed fallback.
        subprocess.run(consumer_command(sdk, consumer), env=host_environment,
                       stdin=subprocess.DEVNULL, check=True, timeout=1800)
        real_directory(consumer / 'sdk-smoke')
        result = load(consumer / 'sdk-smoke/qualification.json')
        if (result['status'] != 'passed' or result['source_commit'] != package['source_commit'] or
                result['profile_sha256'] != package['profile_sha256'] or
                result['system'] != package['system'] or result['binding'] != package['binding']):
            raise ValueError('consumer qualification does not bind the completed archive')
        result['archive'] = package['archive']
        result['source_archive'] = package['source_archive']
        result['fresh_extraction_verified'] = True
        result['consumer_mount'] = 'empty consumer directory only; SDK root read-only; no network'
        result['trust'] = {'source': 'independent caller inputs',
                           'archive_sha256': expected_archive_sha256,
                           'source_archive_sha256': expected_source_archive_sha256,
                           'source_commit': expected_source_commit}
        result['sandbox'] = 'repository-controlled bubblewrap; candidate launcher not executed'
        if load(output / 'package.json') != package:
            raise ValueError('package changed during consumer qualification')
        for field, name, expected in inputs:
            if sha(output / name) != expected:
                raise ValueError('archive changed during consumer qualification: ' + field)
    return package, result


def validate(output, *, expected_archive_sha256, expected_source_archive_sha256,
             expected_source_commit):
    package, result = qualify_archive(output, expected_archive_sha256=expected_archive_sha256,
                                     expected_source_archive_sha256=expected_source_archive_sha256,
                                     expected_source_commit=expected_source_commit)
    (output / 'qualification.json').write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
    # Publish a fixed asset set, excluding build trees, raw command logs and disks.
    assets = [package['archive']['name'], package['source_archive']['name'], 'package.json', 'qualification.json']
    (output / 'SHA256SUMS').write_text(''.join(sha(output / name) + '  ' + name + '\n' for name in assets))
    notes = ('# XOS glibc host SDK prerelease\n\n'
             'Linux x86-64 SDK with static glibc 2.44 C/C++ applications as the default. '
             'The unchanged Preview 2 host tools are included. Its former newlib target SDK '
             'is retained separately under `legacy/newlib`.\n\n'
             'The release was built from `' + package['source_commit'] + '` and its final archive '
             'was freshly extracted. With only an empty consumer work directory mounted, the '
             'installed SDK completed C/C++ init/build/check/pack and ran the packaged ELF bytes '
             'in the included ISO using QEMU TCG. Both applications exited 0 and restored their '
             'resource baselines. C checked glibc version and file contents; C++ checked vector, '
             'thread and exception behavior.\n\n'
             'Download the binary archive and matching sources archive, then verify `SHA256SUMS`. '
             'The sources include the exact GNU glibc and GCC archives, signatures/key material, '
             'and XOS build recipes. `package.json` and `qualification.json` bind this build; '
             'they do not reuse any earlier qualification identity.\n\n'
             'This preview covers the static C/C++ application SDK and the included native '
             'system. It is separate from the complete glibc userland/runtime distribution. '
             'Keep old newlib application profiles and package disks separate.\n')
    (output / 'release-notes.md').write_text(notes)
    print('Final archive independently qualified: ' + package['archive']['name'], flush=True)


def build(args):
    if not re.fullmatch(r'xos-sdk-glibc-preview-[0-9]+', args.tag):
        raise ValueError('use a new numbered glibc preview tag')
    commit = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    if subprocess.check_output(['git', 'status', '--porcelain', '--untracked-files=no'], cwd=ROOT):
        raise ValueError('commit the source changes before building a release')
    output = args.output.resolve()
    if output.exists():
        raise ValueError('release output must not exist')
    output.parent.mkdir(parents=True, exist_ok=True)
    work = args.workdir.resolve()
    work.mkdir(parents=True, exist_ok=False)
    sources, sdks = work / 'sources', work / 'sdk'
    sources.mkdir()
    sdks.mkdir()
    repo = work / 'worktrees/release'
    source_snapshot(repo)
    lock = load(LOCK)
    base_archive = sdks / (lock['base_name'] + '.tar.zst')
    download(lock['base_url'], base_archive, lock['base_sha256'])
    glibc = load(ROOT / 'src/ports/glibc/source_lock.json')
    gcc = load(ROOT / 'src/ports/gcc/source_lock.json')
    gcc_auth = load(ROOT / 'src/ports/gcc/shared_source_auth.json')
    for url, filename, digest in (
        (glibc['upstream_url'], glibc['archive'], glibc['archive_sha256']),
        (gcc['source_url'], gcc['source_archive'], gcc['sha256']),
        (gcc_auth['signature_url'], gcc['source_archive'] + '.sig', gcc_auth['signature_sha256']),
        (gcc_auth['keyring_url'], 'gnu-keyring.gpg', gcc_auth['keyring_sha256']),
    ):
        download(url, sources / filename, digest)
    run(['tar', '--zstd', '-xf', base_archive, '-C', sdks])
    launcher = sdks / lock['base_name'] / 'xos-sdk'

    def inside(arguments):
        # Source/build paths are fixed inside the isolated Preview 2 environment.
        run([launcher, '--workdir', work, '/bin/bash', '-c',
             'cd /work/worktrees/release && exec "$@"', 'sdk-build', *arguments])

    inside(['python3', 'scripts/build_glibc_sdk.py', '--archive', '/work/sources/glibc-2.44.tar.xz',
            '--output', 'build/glibc-c', '--jobs', str(args.jobs)])
    inside(['python3', 'scripts/build_glibc_static_cxx.py', '--archive', '/work/sources/gcc-16.2.0.tar.xz',
            '--signature', '/work/sources/gcc-16.2.0.tar.xz.sig', '--keyring', '/work/sources/gnu-keyring.gpg',
            '--sdk-build', 'build/glibc-c', '--output', 'build/glibc-cxx', '--jobs', str(args.jobs)])
    inside(['python3', 'scripts/create_xypm_profile.py', 'create', '--runtime-family', 'glibc',
            '--sdk-build', 'build/glibc-cxx', '--id', 'xos-x86_64-glibc-host-' + commit[:12], '--cxx',
            '--feature', 'directories', '--feature', 'threads', '--feature', 'stdio_transfer',
            '--output', 'build/profile.json'])
    inside(['python3', 'scripts/package_glibc_sdk.py', '--sdk-build', 'build/glibc-cxx',
            '--profile', 'build/profile.json', '--output', 'build/kit'])
    inside(['python3', 'scripts/build.py', '--output-dir', 'build/system', '--quiet-demos-on-launch'])
    inside(['python3', 'scripts/license_audit.py', '--build', 'build/system'])
    inside(['python3', 'scripts/package_glibc_host_sdk.py', '--base-archive',
            '/work/sdk/' + base_archive.name, '--kit', 'build/kit', '--system', 'build/system',
            '--sources', '/work/sources', '--tag', args.tag, '--source-commit', commit,
            '--output', '/work/release'])
    shutil.move(work / 'release', output)
    # This process just ran the trusted committed producer. Bind its actual
    # output bytes and the Git identity captured before the build; do not let a
    # package manifest nominate its own trust roots in standalone validation.
    validate(output, expected_archive_sha256=sha(output / (args.tag + '-linux-x86_64.tar.zst')),
             expected_source_archive_sha256=sha(output / (args.tag + '-sources.tar.zst')),
             expected_source_commit=commit)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    commands = parser.add_subparsers(dest='command', required=True)
    create = commands.add_parser('build')
    create.add_argument('--tag', required=True)
    create.add_argument('--workdir', type=Path, required=True)
    create.add_argument('--output', type=Path, required=True)
    create.add_argument('--jobs', type=int, choices=range(1, 9), default=2)
    check = commands.add_parser('validate')
    check.add_argument('--output', type=Path, required=True)
    check.add_argument('--expected-archive-sha256', required=True)
    check.add_argument('--expected-source-archive-sha256', required=True)
    check.add_argument('--expected-source-commit', required=True)
    args = parser.parse_args()
    if args.command == 'build':
        build(args)
    else:
        validate(args.output.resolve(strict=True), expected_archive_sha256=args.expected_archive_sha256,
                 expected_source_archive_sha256=args.expected_source_archive_sha256,
                 expected_source_commit=args.expected_source_commit)


if __name__ == '__main__':
    main()
