# SPDX-License-Identifier: Apache-2.0
"""Build a complete, same-profile GHCR candidate from checksum-locked inputs."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import time

from build_glibc_host_sdk import LOCK, download, load
from release_xypm_ghcr import PORTS, PROFILE
from xypm_format import sha_file

CMAKE_ARCHIVE = 'cmake-3.31.8-linux-x86_64.tar.gz'
CMAKE_SHA256 = '630615d8e98ac33eba7fbe472626dff5c899c85af3c024585ae109166a6909d0'


def run(*command, **kwargs):
    subprocess.run(list(map(str, command)), check=True, **kwargs)


def inside(directory, generation):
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
    for port in PORTS:
        lock = load(Path('src/ports') / port / 'source_lock.json')
        output = directory / port
        revision = int(os.environ['XOS_RELEASE_REVISION'])
        env = {**os.environ, 'XOS_SDK': str(sdk), 'XOS_GLIBC_PROFILE': str(profile),
               'XOS_SOURCE_ARCHIVE': str(sources / lock['archive']), 'XOS_OUT': str(output),
               'XOS_ONIGURUMA_ARCHIVE': str(sources / 'libonig_6.9.10.orig.tar.gz'),
               'XOS_PACKAGE_REVISION': str(revision)}
        run('python3', f'src/ports/{port}/build.py', env=env)
        package, = output.glob('*.xpk')
        shutil.copyfile(package, bundle / (port + '.xpk'))
    shutil.copyfile(sources / 'lwip-2.2.1.tar.xz', bundle / 'lwip.tar.xz')
    pem = sources / 'ca.pem'
    run('python3', 'scripts/package_tls_trust_store.py', '--pem', pem,
        '--source-sha256', sha_file(pem), '--source-url', 'https://packages.ubuntu.com/jammy/ca-certificates',
        '--generation', str(generation), '--output', bundle / 'ca.bin')
    with tarfile.open(bundle / 'sources.tar.gz', 'w:gz') as archive:
        archive.add(directory / 'port_source.tar', arcname='xos-source.tar')
        archive.add(sources, arcname='upstream')
        archive.add(sdk / 'glibc-2.44', arcname='glibc-2.44-patched')
    entries = sorted(bundle.iterdir())
    (bundle / 'SHA256SUMS').write_text(''.join(f'{sha_file(p)}  {p.name}\n' for p in entries))


def prepare(directory):
    directory.mkdir()
    sources = directory / 'inputs'
    sources.mkdir()
    with (directory / 'port_source.tar').open('wb') as stream:
        subprocess.run(['git', 'archive', 'HEAD', 'LICENSE', 'scripts', 'src/ports',
                        'src/shared', 'src/user', 'config'], stdout=stream, check=True)
    cmake = directory / CMAKE_ARCHIVE
    download('https://github.com/Kitware/CMake/releases/download/v3.31.8/' + CMAKE_ARCHIVE,
             cmake, CMAKE_SHA256)
    with tarfile.open(cmake) as archive:
        archive.extractall(directory, filter='data')
    locks = [Path('src/ports') / port / 'source_lock.json' for port in (*PORTS, 'lwip')]
    locks.append(Path('src/ports/jq/oniguruma.lock.json'))
    upstream = [load(lock) for lock in locks]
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('phase', choices=('prepare', 'build'))
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--ca-generation', type=int, default=20261129)
    args = parser.parse_args()
    directory = args.directory.resolve()
    if args.phase == 'prepare':
        prepare(directory)
    else:
        inside(directory, args.ca_generation)


if __name__ == '__main__':
    main()
