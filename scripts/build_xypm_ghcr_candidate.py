# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build a complete, same-profile GHCR candidate from checksum-locked inputs."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import tarfile
import time

from build_glibc_host_sdk import LOCK, download, load
from build_glibc_sdk import inputs as glibc_inputs
from release_xypm_ghcr import PORTS, PROFILE
import xypm_vim_candidate as vim
from xypm_format import (MAX_ARCHIVE, MAX_MANIFEST, canonical, load_json, require,
                         sha_file, strict_json, verify_package)
from xypm_ghcr_catalog import header as catalog_header
from xypm_sdk_profile import relative_file, verify_profile

ROOT = Path(__file__).resolve().parents[1]
CMAKE_ARCHIVE = 'cmake-3.31.8-linux-x86_64.tar.gz'
CMAKE_SHA256 = '630615d8e98ac33eba7fbe472626dff5c899c85af3c024585ae109166a6909d0'
SDK_LIMIT = 512 * 1024 ** 2
SYSTEM_LIMIT = 2 * 1024 ** 3
MEMBER_LIMIT = 16384
COMMON_MEMBERS = {'profile.json', 'xypm.elf', 'ca.bin', 'lwip.tar.xz', 'sources.tar.gz',
                  'sdk.tar', 'source.json', 'installer-receipt.json', 'SHA256SUMS'}
BUNDLE_MEMBERS = COMMON_MEMBERS | {name + suffix for name in PORTS for suffix in ('.xpk', '-receipt.json')}
VIM_MEMBERS = COMMON_MEMBERS | vim.MEMBERS


def source_commit(value):
    require(isinstance(value, str) and re.fullmatch(r'[0-9a-f]{40}', value),
            'expected an explicit source commit')
    return value


def repository_inputs():
    paths = [ROOT / name for name in ('Makefile', 'VERSION', 'LICENSE', 'NOTICE')]
    for folder in ('src', 'scripts', 'tests', 'config', 'licenses', '.github'):
        paths.extend(path for path in (ROOT / folder).rglob('*')
                     if path.is_file() and '__pycache__' not in path.parts
                     and '.cache' not in path.parts and path.suffix != '.pyc')
    return {path.relative_to(ROOT).as_posix(): sha_file(relative_file(ROOT, path.relative_to(ROOT).as_posix()))
            for path in sorted(set(paths))}


def system_inputs():
    # This is the source set consumed by scripts/build.py, including new files.
    paths = [ROOT / name for name in ('Makefile', 'VERSION', 'LICENSE', 'NOTICE')]
    paths.extend(path for path in sorted((ROOT / 'licenses').glob('*')) if path.is_file())
    suffixes = ('.asm', '.s', '.sh', '.inc', '.py', '.cpp', '.hpp', '.c', '.h',
                '.ld', '.json', '.lldb', '.patch')
    for folder in ('src', 'scripts', 'tests', 'config'):
        paths.extend(path for path in sorted((ROOT / folder).rglob('*')) if path.suffix in suffixes)
    return {path.relative_to(ROOT).as_posix(): sha_file(relative_file(ROOT, path.relative_to(ROOT).as_posix()))
            for path in paths}


def relative_name(name):
    require(isinstance(name, str) and name and '\\' not in name
            and all(32 <= ord(c) < 127 for c in name), 'invalid capsule path')
    path = PurePosixPath(name)
    require(not path.is_absolute() and name == path.as_posix()
            and all(part not in ('.', '..') for part in path.parts), 'unconfined capsule path')
    return name


def capsule_inventory(path, limit, output=None):
    """Read bounded regular-only ustar data; never run a received program.

    Reject extension headers before parsing their payload, so a PAX length or
    GNU sparse descriptor cannot cause an unbounded allocation. Only the small
    manifest and binding JSON are retained in memory. Optional extraction is
    used by read-only jobs into an exclusively created directory.
    """
    descriptor = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(descriptor, 'rb') as stream:
        before = os.fstat(stream.fileno())
        require(stat.S_ISREG(before.st_mode) and 1024 <= before.st_size <= limit
                and before.st_size % 512 == 0, 'invalid capsule type, size or alignment')
        if output is not None:
            output.mkdir(parents=True, exist_ok=False)
        files, sizes, metadata, consumed = {}, {}, {}, 0
        digest = hashlib.sha256()

        def read(size):
            nonlocal consumed
            require(0 <= size <= before.st_size - consumed, 'capsule exceeds captured size')
            data = stream.read(size)
            require(len(data) == size, 'truncated capsule')
            consumed += size
            digest.update(data)
            return data

        try:
            while True:
                block = read(512)
                if not any(block):
                    require(read(512) == bytes(512), 'missing capsule terminator')
                    while consumed < before.st_size:
                        require(not any(read(min(65536, before.st_size - consumed))),
                                'nonzero capsule trailer')
                    break
                require(len(files) < MEMBER_LIMIT and block[257:265] == b'ustar\x0000'
                        and block[156:157] in (b'0', b'\0') and not any(block[157:257]),
                        'capsule must contain bounded regular ustar members only')
                info = tarfile.TarInfo.frombuf(block, 'utf-8', 'strict')
                name = relative_name(info.name)
                require(name not in files and 0 <= info.size <= limit - consumed,
                        'duplicate or oversized capsule member')
                require(not info.mode & 0o7000, 'special capsule mode rejected')
                capture = name in ('manifest.json', 'system-binding.json')
                require(not capture or info.size <= MAX_MANIFEST, 'capsule metadata exceeds budget')
                target = None
                if output is not None:
                    destination = output / name
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    target = destination.open('xb')
                member_hash, remaining, chunks = hashlib.sha256(), info.size, []
                try:
                    while remaining:
                        data = read(min(65536, remaining))
                        remaining -= len(data)
                        member_hash.update(data)
                        if target is not None:
                            target.write(data)
                        if capture:
                            chunks.append(data)
                finally:
                    if target is not None:
                        target.close()
                if capture:
                    metadata[name] = strict_json(b''.join(chunks))
                files[name], sizes[name] = member_hash.hexdigest(), info.size
                require(not any(read((-info.size) % 512)), 'nonzero capsule member padding')
            after = os.fstat(stream.fileno())
            require((before.st_size, before.st_mtime_ns, before.st_ctime_ns) ==
                    (after.st_size, after.st_mtime_ns, after.st_ctime_ns) and stream.read(1) == b'',
                    'capsule changed during inspection')
        except BaseException:
            if output is not None:
                shutil.rmtree(output)
            raise
    return {'sha256': digest.hexdigest(), 'files': files, 'sizes': sizes, 'metadata': metadata}


def write_capsule(output, files):
    with output.open('xb') as stream:
        with tarfile.open(fileobj=stream, mode='w', format=tarfile.USTAR_FORMAT) as archive:
            for name, source in sorted(files.items()):
                relative_name(name)
                if isinstance(source, bytes):
                    handle, length = io.BytesIO(source), len(source)
                else:
                    require(source.is_file() and not source.is_symlink(), 'capsule source must be regular')
                    handle, length = source.open('rb'), source.stat().st_size
                with handle:
                    info = tarfile.TarInfo(name)
                    info.size, info.mode = length, 0o644
                    archive.addfile(info, handle)


def sdk_capsule(sdk, profile, output):
    verify_profile(profile, 'glibc', sdk)
    manifest = load_json(sdk / 'manifest.json')
    require(manifest['inputs'] == glibc_inputs(), 'SDK was built from another source snapshot')
    names = {'manifest.json', *('sysroot/' + name for name in manifest['artifacts'])}
    names.update(profile['sdk_binding']['source_authentication']['verification_files'])
    write_capsule(output, {name: relative_file(sdk, name) for name in names})
    verify_sdk_capsule(output, profile)
    verify_profile(profile, 'glibc', sdk)


def verify_sdk_capsule(archive, profile):
    inventory = capsule_inventory(archive, SDK_LIMIT)
    manifest = inventory['metadata'].get('manifest.json', {})
    binding = profile['sdk_binding']
    require(inventory['files'].get('manifest.json') == binding['sdk_manifest_sha256']
            and manifest.get('inputs') == glibc_inputs(), 'SDK manifest or source snapshot differs')
    artifacts = manifest.get('artifacts', {})
    require(isinstance(artifacts, dict) and artifacts, 'SDK artifact inventory missing')
    expected = {'sysroot/' + relative_name(name): digest for name, digest in artifacts.items()}
    expected['manifest.json'] = binding['sdk_manifest_sha256']
    authentication = binding['source_authentication']
    expected.update(authentication['verification_files'])
    require(expected == inventory['files'], 'SDK capsule is not the complete declared deployment tree')
    require(hashlib.sha256(canonical(artifacts)).hexdigest() == binding['sdk_tree_sha256']
            and profile['sdk_tree_sha256'] == [binding['sdk_tree_sha256']], 'SDK inventory differs from profile')
    require(manifest['source_verification_report_sha256'] == authentication['report_sha256']
            and manifest['source_sha256'] == authentication['archive_sha256'], 'SDK source authentication differs')
    return manifest


def unpack_sdk(bundle, output, expected_source_commit):
    identity = verify_bundle(bundle, expected_source_commit)
    capsule_inventory(bundle / 'sdk.tar', SDK_LIMIT, output)
    verify_profile(load_json(bundle / 'profile.json'), 'glibc', output)
    require(identity == verify_bundle(bundle, expected_source_commit), 'candidate changed while unpacking SDK')
    return identity


def verify_bundle(bundle, expected_source_commit, *, vim_only=False):
    """Statically bind a transported candidate; this function executes no payload."""
    source_commit(expected_source_commit)
    require(bundle.is_dir() and not bundle.is_symlink(), 'candidate root must be a real directory')
    names = {path.name for path in bundle.iterdir()}
    members = VIM_MEMBERS if vim_only else BUNDLE_MEMBERS
    require(names == members or (not vim_only and names == members | {'handoff.json'}),
            'candidate member set differs')
    limits = {'sdk.tar': SDK_LIMIT, 'sources.tar.gz': 8 * 1024 ** 3, 'lwip.tar.xz': 128 * 1024 ** 2,
              'xypm.elf': 64 * 1024 ** 2, 'ca.bin': 8 * 1024 ** 2}
    for name in members:
        limit = MAX_ARCHIVE if name.endswith('.xpk') else limits.get(name, MAX_MANIFEST)
        require(relative_file(bundle, name).stat().st_size <= limit, 'candidate member exceeds budget: ' + name)
    files = {name: sha_file(relative_file(bundle, name)) for name in sorted(members - {'SHA256SUMS'})}
    expected_sums = ''.join(f'{digest}  {name}\n' for name, digest in files.items())
    require((bundle / 'SHA256SUMS').read_text() == expected_sums, 'candidate checksum set differs')
    source = load_json(bundle / 'source.json')
    require(type(source.get('schema')) is int and source['schema'] == 1
            and source.get('source_commit') == expected_source_commit
            and source.get('inputs') == repository_inputs(), 'candidate source identity differs')
    require(source.get('vim_only', False) is vim_only, 'candidate selection differs')
    require(type(source.get('release_revision')) is int and 0 < source['release_revision'] < 10 ** 9,
            'invalid candidate release revision')
    require(source.get('host_sdk_archive_sha256') == load(LOCK)['base_sha256']
            and source.get('cmake_archive_sha256') == CMAKE_SHA256,
            'candidate build-tool locks differ')
    profile = load_json(bundle / 'profile.json')
    require(profile.get('id') == PROFILE and profile.get('runtime_family') == 'glibc', 'candidate profile differs')
    sdk = verify_sdk_capsule(bundle / 'sdk.tar', profile)
    installer = load_json(bundle / 'installer-receipt.json')
    require(installer.get('status') == 'linked' and installer.get('profile') == PROFILE
            and installer.get('xypm_installer') is True and installer.get('network_wire_version') == 2
            and installer.get('elf_sha256') == files['xypm.elf']
            and installer.get('sdk_manifest_sha256') == profile['sdk_binding']['sdk_manifest_sha256']
            and installer.get('glibc_source_sha256') == sdk['source_sha256']
            and installer.get('glibc_verification_sha256') == sdk['source_verification_report_sha256']
            and installer.get('test_root_header_sha256') is None
            and 'xypm_fixture_port' not in installer and 'trust_fixture_sha256' not in installer,
            'installer receipt does not bind the production candidate')
    require(installer.get('inputs') and all(source['inputs'].get(name) == digest
            for name, digest in installer['inputs'].items()), 'installer source receipt differs')
    tls_lock = load_json(ROOT / 'src/ports/native_tls/source_lock.json')
    require(installer['archive_sha256'] == tls_lock['archive_sha256'], 'installer upstream source differs')
    for port in (('vim',) if vim_only else PORTS):
        receipt = load_json(bundle / (port + '-receipt.json'))
        internal_path = 'usr/share/' + port + '/build_receipt.json'
        data = bytearray()

        def capture(event, entry, chunk):
            if entry['path'] == internal_path:
                require(entry['size'] <= MAX_MANIFEST and len(data) + len(chunk) <= MAX_MANIFEST,
                        'port receipt exceeds budget')
                if event == 'data':
                    data.extend(chunk)

        checked = verify_package(bundle / (port + '.xpk'), profile, files[port + '.xpk'], sink=capture)
        package = checked['manifest']
        lock = load_json(ROOT / 'src/ports' / port / 'source_lock.json')
        if vim_only:
            vim.verify_vim(bundle, source, files, sdk, package, receipt, strict_json(bytes(data)),
                           profile['sdk_binding']['sdk_manifest_sha256'])
            continue
        require(package['id'] == receipt.get('package_id') == 'thirdparty.' + port
                and package['revision'] == receipt.get('revision') == source['release_revision']
                and package['upstream_version'] == receipt.get('upstream_version') == lock['version']
                and receipt.get('status') == 'packed_guest_not_run'
                and receipt.get('outputs', {}).get('sha256') == checked['sha256']
                and receipt.get('recipe_sha256') == source['inputs']['src/ports/' + port + '/build.py']
                and receipt.get('input') == {'archive': lock['archive'], 'sha256': lock['sha256']},
                'port receipt does not bind the current package: ' + port)
        selected = receipt.get('sdk', {})
        require(selected.get('runtime_family') == 'glibc' and selected.get('target_profile') == PROFILE
                and selected.get('sdk_manifest_sha256') == profile['sdk_binding']['sdk_manifest_sha256']
                and selected.get('sdk_tree_sha256') == profile['sdk_binding']['sdk_tree_sha256'],
                'port SDK differs: ' + port)
        embedded = dict(receipt)
        embedded.pop('outputs')
        embedded['status'] = 'cross_built_guest_not_run'
        require(strict_json(bytes(data)) == embedded, 'embedded and final port receipts differ: ' + port)
    require(source['upstream_inputs']['lwip-2.2.1.tar.xz'] == files['lwip.tar.xz'], 'lwIP archive differs')
    require(all(sha_file(relative_file(bundle, name)) == digest for name, digest in files.items()),
            'candidate changed during verification')
    return {'schema': 1, 'source_commit': expected_source_commit, 'files': files,
            'sdk_manifest_sha256': profile['sdk_binding']['sdk_manifest_sha256'],
            'sdk_tree_sha256': profile['sdk_binding']['sdk_tree_sha256']}


def system_artifacts(manifest):
    entries = manifest.get('artifacts')
    require(isinstance(entries, dict) and entries, 'system artifact inventory missing')
    require(not {'manifest.json', 'system-binding.json'} & entries.keys(),
            'system artifacts contain reserved capsule metadata')
    for name, item in entries.items():
        relative_name(name)
        require(isinstance(item, dict) and set(item) == {'bytes', 'sha256'}
                and type(item['bytes']) is int and 0 <= item['bytes'] <= SYSTEM_LIMIT
                and isinstance(item['sha256'], str) and re.fullmatch(r'[0-9a-f]{64}', item['sha256']),
                'invalid system artifact identity')
    return {name: item['sha256'] for name, item in entries.items()}


def verify_system(system):
    manifest = load_json(relative_file(system, 'manifest.json'))
    require(manifest['sources'] == system_inputs(), 'system source snapshot differs')
    artifacts = system_artifacts(manifest)
    require(all(sha_file(relative_file(system, name)) == digest and
                (system / name).stat().st_size == manifest['artifacts'][name]['bytes']
                for name, digest in artifacts.items()), 'system artifact differs')
    return {'manifest_sha256': sha_file(system / 'manifest.json'), 'build_id': manifest['build_id'],
            'image_sha256': artifacts['xos-install.iso'], 'artifacts': artifacts}


def pack_system(system, output, expected_source_commit):
    binding = {'schema': 1, 'source_commit': source_commit(expected_source_commit), **verify_system(system)}
    files = {name: relative_file(system, name) for name in ('manifest.json', *binding['artifacts'])}
    files['system-binding.json'] = canonical(binding)
    write_capsule(output, files)
    require(verify_system_archive(output, expected_source_commit)['binding'] == binding,
            'system changed during packing')


def verify_system_archive(archive, expected_source_commit):
    inventory = capsule_inventory(archive, SYSTEM_LIMIT)
    manifest = inventory['metadata'].get('manifest.json', {})
    binding = inventory['metadata'].get('system-binding.json', {})
    require(type(binding.get('schema')) is int and binding['schema'] == 1
            and binding.get('source_commit') == source_commit(expected_source_commit)
            and manifest.get('sources') == system_inputs(), 'system capsule source identity differs')
    artifacts = system_artifacts(manifest)
    expected = {**artifacts, 'manifest.json': inventory['files']['manifest.json'],
                'system-binding.json': inventory['files']['system-binding.json']}
    require(inventory['files'] == expected
            and all(inventory['sizes'][name] == manifest['artifacts'][name]['bytes'] for name in artifacts)
            and binding.get('artifacts') == artifacts
            and binding.get('manifest_sha256') == inventory['files']['manifest.json']
            and binding.get('build_id') == manifest['build_id']
            and binding.get('image_sha256') == artifacts['xos-install.iso'], 'system capsule artifacts differ')
    return {'sha256': inventory['sha256'], 'binding': binding, 'manifest': manifest}


def unpack_system(archive, output, expected_source_commit):
    before = verify_system_archive(archive, expected_source_commit)
    capsule_inventory(archive, SYSTEM_LIMIT, output)
    require(verify_system(output) == {key: before['binding'][key] for key in
            ('manifest_sha256', 'build_id', 'image_sha256', 'artifacts')}, 'unpacked system differs')
    require(before == verify_system_archive(archive, expected_source_commit), 'system capsule changed')


def verify_guest_report(report_path, bundle, system_manifest_path, expected_source_commit):
    """Verify an authenticated qualification report without running guest code.

    The caller must first authenticate the report's workflow handoff. These
    semantic checks do not turn a self-supplied report into independent proof.
    """
    report = load_json(report_path)
    candidate = verify_bundle(bundle, expected_source_commit)
    profile = load_json(bundle / 'profile.json')
    system = load_json(system_manifest_path)
    before = report.get('inputs_before', {})
    artifacts = system_artifacts(system)
    system_identity = {'manifest_sha256': sha_file(system_manifest_path), 'build_id': system['build_id'],
                       'image_sha256': artifacts['xos-install.iso'], 'artifacts': artifacts}
    sdk_identity = {'status': 'candidate_binding_verified', 'runtime_family': 'glibc',
                    'profile_id': profile['id'],
                    'profile_sha256': hashlib.sha256(canonical(profile)).hexdigest(),
                    'sdk_tree_sha256': profile['sdk_binding']['sdk_tree_sha256'],
                    'guest_qualification': 'not_run'}
    require(report.get('status') == 'passed'
            and report.get('qualification_scope') == 'full_lifecycle_and_named_install'
            and before == report.get('inputs_after')
            and type(before.get('schema')) is int and before['schema'] == 1
            and before.get('source_commit') == expected_source_commit
            and before.get('candidate') == candidate and before.get('system') == system_identity
            and before.get('sdk_binding') == sdk_identity and system['sources'] == system_inputs(),
            'qualification source, SDK, artifact or before/after binding differs')
    require(report.get('image_sha256') == artifacts['xos-install.iso']
            and report.get('profile_sha256') == candidate['files']['profile.json']
            and report.get('xypm_sha256') == candidate['files']['xypm.elf']
            and report.get('ca_sha256') == candidate['files']['ca.bin']
            and report.get('profile') == PROFILE
            and report.get('catalog_sha256') == before.get('catalog_sha256') ==
                before.get('expected_catalog_sha256') == system.get('xypm_ghcr_catalog_sha256'),
            'qualification input identity differs')
    catalog = system.get('xypm_ghcr_catalog', {})
    require(catalog.get('ca_sha256') == report['ca_sha256']
            and system.get('xypm_ghcr_catalog_header') == 'xypm_ghcr_catalog.hpp'
            and artifacts.get('xypm_ghcr_catalog.hpp') == hashlib.sha256(catalog_header(catalog).encode()).hexdigest(),
            'qualification catalog is not bound to the system')
    require(set(report.get('packages', {})) == set(catalog.get('packages', {})) == set(PORTS)
            and report.get('full_lifecycle') is True and set(report.get('lifecycle', {})) == set(PORTS),
            'qualification does not cover all four package lifecycles')
    for port, pins in catalog['packages'].items():
        require(pins.get('xpk_sha256') == candidate['files'][port + '.xpk']
                and report['packages'][port] == {**pins, 'installed': True, 'cold_boot_verified': True},
                'named installation does not bind candidate: ' + port)
        lifecycle = report['lifecycle'][port]
        require(lifecycle.get('status') == 'passed' and lifecycle.get('package') == 'thirdparty.' + port
                and lifecycle.get('checks') == ['install', 'recover', 'removed']
                and lifecycle.get('xpk_sha256') == pins['xpk_sha256']
                and lifecycle.get('profile') == PROFILE
                and lifecycle.get('profile_sha256') == report['profile_sha256']
                and lifecycle.get('image_sha256') == report['image_sha256']
                and lifecycle.get('xypm_sha256') == report['xypm_sha256'],
                'functional lifecycle did not qualify this candidate: ' + port)
    return report


def run(*command, **kwargs):
    subprocess.run(list(map(str, command)), check=True, **kwargs)


def inside(directory, generation, expected_source_commit, *, vim_only=False):
    prepared = load_json(directory / 'prepared-source.json')
    require(prepared['source_commit'] == source_commit(expected_source_commit)
            and prepared['inputs'] == repository_inputs(), 'prepared source snapshot differs')
    require(prepared.get('vim_only', False) is vim_only, 'prepared candidate selection differs')
    revision = int(os.environ['XOS_RELEASE_REVISION'])
    require(0 < revision < 10 ** 9, 'invalid release revision')
    sdk = directory / 'glibc-sdk'
    bundle = directory / 'candidate'
    bundle.mkdir()
    sources = directory / 'inputs'
    run('python3', 'scripts/build_glibc_sdk.py', '--archive', sources / 'glibc-2.44.tar.xz',
        '--output', sdk, '--jobs', '4')
    profile = bundle / 'profile.json'
    run('python3', 'scripts/create_xypm_profile.py', 'create', '--runtime-family', 'glibc',
        '--sdk-build', sdk, '--id', PROFILE, '--feature', 'threads', '--feature', 'directories',
        '--output', profile)
    installer = directory / 'installer'
    run('python3', 'src/ports/native_tls/build_probe.py', '--archive', sources / 'mbedtls-4.1.1.tar.bz2',
        '--sdk', sdk, '--output', installer, '--xypm-profile', profile, '--xypm-installer')
    shutil.copyfile(installer / 'xypm.elf', bundle / 'xypm.elf')
    shutil.copyfile(installer / 'receipt.json', bundle / 'installer-receipt.json')
    installer_receipt = load_json(installer / 'receipt.json')
    require(all(sha_file(relative_file(installer, name)) == digest
                for name, digest in installer_receipt['archives'].items()), 'installer archive changed')
    if vim_only:
        vim.build_vim(directory, sdk, profile, sources, bundle, run)
    for port in (() if vim_only else PORTS):
        lock = load(Path('src/ports') / port / 'source_lock.json')
        output = directory / port
        env = {**os.environ, 'XOS_SDK': str(sdk), 'XOS_GLIBC_PROFILE': str(profile),
               'XOS_SOURCE_ARCHIVE': str(sources / lock['archive']), 'XOS_OUT': str(output),
               'XOS_ONIGURUMA_ARCHIVE': str(sources / 'libonig_6.9.10.orig.tar.gz'),
               'XOS_PACKAGE_REVISION': str(revision)}
        run('python3', f'src/ports/{port}/build.py', env=env)
        package, = output.glob('*.xpk')
        shutil.copyfile(package, bundle / (port + '.xpk'))
        shutil.copyfile(output / 'build_receipt.json', bundle / (port + '-receipt.json'))
    shutil.copyfile(sources / 'lwip-2.2.1.tar.xz', bundle / 'lwip.tar.xz')
    pem = sources / 'ca.pem'
    run('python3', 'scripts/package_tls_trust_store.py', '--pem', pem,
        '--source-sha256', sha_file(pem), '--source-url', 'https://packages.ubuntu.com/jammy/ca-certificates',
        '--generation', str(generation), '--output', bundle / 'ca.bin')
    with tarfile.open(bundle / 'sources.tar.gz', 'w:gz') as archive:
        archive.add(directory / 'port_source.tar', arcname='xos-source.tar')
        archive.add(sources, arcname='upstream')
        archive.add(sdk / 'glibc-2.44', arcname='glibc-2.44-patched')
    sdk_capsule(sdk, load_json(profile), bundle / 'sdk.tar')
    require(prepared['inputs'] == repository_inputs(), 'source changed during candidate build')
    require(prepared['upstream_inputs'] == {p.name: sha_file(p) for p in sources.iterdir()},
            'upstream input changed during candidate build')
    (bundle / 'source.json').write_bytes(canonical({**prepared, 'release_revision': revision}))
    entries = sorted(bundle.iterdir())
    (bundle / 'SHA256SUMS').write_text(''.join(f'{sha_file(p)}  {p.name}\n' for p in entries))
    verify_bundle(bundle, expected_source_commit, vim_only=vim_only)


def prepare(directory, expected_source_commit, *, vim_only=False):
    expected_source_commit = source_commit(expected_source_commit)
    require(subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip() == expected_source_commit,
            'checkout differs from the requested source commit')
    run('git', 'diff', '--exit-code', 'HEAD', '--', 'Makefile', 'VERSION', 'LICENSE', 'NOTICE',
        'scripts', 'tests', 'src', 'config', 'licenses', '.github')
    require(not subprocess.check_output(['git', 'ls-files', '--others', '--exclude-standard',
            'scripts', 'tests', 'src', 'config', 'licenses', '.github']), 'untracked source inputs rejected')
    source_inputs = repository_inputs()
    directory.mkdir()
    sources = directory / 'inputs'
    sources.mkdir()
    with (directory / 'port_source.tar').open('wb') as stream:
        subprocess.run(['git', 'archive', 'HEAD', 'Makefile', 'VERSION', 'LICENSE', 'NOTICE',
                        'licenses', 'scripts', 'src', 'tests', 'config', '.github'], stdout=stream, check=True)
    cmake = directory / CMAKE_ARCHIVE
    download('https://github.com/Kitware/CMake/releases/download/v3.31.8/' + CMAKE_ARCHIVE,
             cmake, CMAKE_SHA256)
    with tarfile.open(cmake) as archive:
        archive.extractall(directory, filter='data')
    ports = () if vim_only else PORTS
    upstream = [load(Path('src/ports') / port / 'source_lock.json') for port in (*ports, 'lwip')]
    if vim_only:
        upstream.extend(vim.upstream_locks())
    else:
        upstream.append(load(Path('src/ports/jq/oniguruma.lock.json')))
    for port, archive in (('glibc', 'glibc-2.44.tar.xz'), ('native_tls', 'mbedtls-4.1.1.tar.bz2')):
        lock = load(Path('src/ports') / port / 'source_lock.json')
        upstream.append({'url': lock.get('upstream_url') or lock['archive_url'],
                         'archive': archive, 'sha256': lock['archive_sha256']})
    for lock in upstream:
        urls = dict.fromkeys((lock['url'].replace('mirrors.aliyun.com/debian', 'deb.debian.org/debian'), lock['url']))
        path = sources / lock['archive']
        for attempt in range(6):
            try:
                download(list(urls)[attempt % len(urls)], path, lock['sha256'])
                break
            except (OSError, ValueError):
                path.unlink(missing_ok=True)
                if attempt == 5:
                    raise
                time.sleep(attempt + 1)
    shutil.copyfile('/etc/ssl/certs/ca-certificates.crt', sources / 'ca.pem')
    lock = load(LOCK)
    archive = directory / (lock['base_name'] + '.tar.zst')
    download(lock['base_url'], archive, lock['base_sha256'])
    run('tar', '--zstd', '-xf', archive, '-C', directory)
    require(source_inputs == repository_inputs(), 'source changed during preparation')
    (directory / 'prepared-source.json').write_bytes(canonical({
        'schema': 1, 'source_commit': expected_source_commit, 'inputs': source_inputs,
        **({'vim_only': True} if vim_only else {}),
        'upstream_inputs': {p.name: sha_file(p) for p in sources.iterdir()},
        'host_sdk_archive_sha256': lock['base_sha256'], 'cmake_archive_sha256': CMAKE_SHA256,
    }))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='phase', required=True)
    for phase in ('prepare', 'build', 'unpack-sdk', 'pack-system', 'unpack-system', 'verify-bundle'):
        cmd = sub.add_parser(phase)
        cmd.add_argument('--source-commit', required=True)
        if phase in ('prepare', 'build', 'verify-bundle'):
            cmd.add_argument('--port', action='append', choices=('vim',),
                             help='build or verify the separate manual Vim candidate')
        if phase in ('prepare', 'build'):
            cmd.add_argument('--directory', type=Path, required=True)
            cmd.add_argument('--ca-generation', type=int, default=20261129)
        if phase in ('unpack-sdk', 'verify-bundle'):
            cmd.add_argument('--bundle', type=Path, required=True)
        if phase in ('unpack-sdk', 'pack-system', 'unpack-system'):
            cmd.add_argument('--output', type=Path, required=True)
        if phase == 'pack-system':
            cmd.add_argument('--system', type=Path, required=True)
        if phase == 'unpack-system':
            cmd.add_argument('--archive', type=Path, required=True)
    args = parser.parse_args()
    selection = getattr(args, 'port', None)
    if selection and len(selection) != 1:
        parser.error('duplicate port selection')
    vim_only = selection == ['vim']
    if args.phase == 'prepare':
        prepare(args.directory.resolve(), args.source_commit, vim_only=vim_only)
    elif args.phase == 'build':
        inside(args.directory.resolve(), args.ca_generation, args.source_commit, vim_only=vim_only)
    elif args.phase == 'unpack-sdk':
        unpack_sdk(args.bundle, args.output, args.source_commit)
    elif args.phase == 'verify-bundle':
        print(json.dumps(verify_bundle(args.bundle, args.source_commit, vim_only=vim_only), sort_keys=True))
    elif args.phase == 'pack-system':
        pack_system(args.system, args.output, args.source_commit)
    elif args.phase == 'unpack-system':
        unpack_system(args.archive, args.output, args.source_commit)


if __name__ == '__main__':
    main()
