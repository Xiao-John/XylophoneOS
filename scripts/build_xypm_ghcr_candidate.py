# SPDX-License-Identifier: Apache-2.0
"""Build a complete, same-profile GHCR candidate from checksum-locked inputs."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import time

from build_glibc_host_sdk import LOCK, download, load
from glibc_g1_probe import clean_build_environment
from release_xypm_ghcr import PORTS, AVAILABLE_PORTS, PROFILE
from xypm_format import sha_file

CMAKE_ARCHIVE = 'cmake-3.31.8-linux-x86_64.tar.gz'
CMAKE_SHA256 = '630615d8e98ac33eba7fbe472626dff5c899c85af3c024585ae109166a6909d0'
# Root mtime in the SHA-256-locked Vim 9.1.0000 codeload archive.
VIM_SOURCE_DATE_EPOCH = '1704210671'
SOURCE_PATHS = ('LICENSE', 'licenses', 'scripts', 'src/ports', 'src/shared', 'src/user', 'config')


def run(*command, **kwargs):
    subprocess.run(list(map(str, command)), check=True, **kwargs)


def vim_build_environment(inherited):
    env, _ = clean_build_environment(inherited)
    selectors = {'LIBS', 'PKG_CONFIG', 'PYTHONPATH', 'PYTHONHOME', 'ENV', 'BASH_ENV',
                 'TERMINFO', 'TERMINFO_DIRS', 'NCURSES_ROOT'}
    for name in list(env):
        if (name in selectors or name.startswith(('ac_cv_', 'vim_cv_'))
                or name.endswith(('_CFLAGS', '_CPPFLAGS', '_LDFLAGS', '_LIBS'))):
            del env[name]
    env.update(LC_ALL='C', CONFIG_SITE=os.devnull, PKG_CONFIG_PATH='', PKG_CONFIG_LIBDIR=os.devnull,
               SOURCE_DATE_EPOCH=VIM_SOURCE_DATE_EPOCH)
    return env


def require_committed_source():
    status = subprocess.check_output(['git', 'status', '--porcelain=v1', '--untracked-files=all',
                                      '--', *SOURCE_PATHS])
    if status:
        raise ValueError('candidate sources differ from HEAD; commit or use a clean checkout before source capture')


def inside(directory, generation, ports):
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
    for port in (name for name in ports if name != 'vim'):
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
    if 'vim' in ports:
        vim_env = vim_build_environment(os.environ)
        gcc_lock = load(Path('src/ports/gcc/source_lock.json'))
        compiler_version = subprocess.check_output(['x86_64-elf-gcc', '-dumpfullversion', '-dumpversion'],
                                                   env=vim_env, text=True).strip()
        if compiler_version != gcc_lock['version']:
            raise ValueError('Vim compiler version differs from locked GCC source version')
        gcc_archive = sources / gcc_lock['source_archive']
        gcc_verification = directory / 'gcc-source-verification'
        run('python3', 'scripts/verify_gcc_shared_source.py', '--archive', gcc_archive,
            '--signature', sources / (gcc_lock['source_archive'] + '.sig'),
            '--keyring', sources / 'gnu-keyring.gpg', '--output', gcc_verification, env=vim_env)
        shutil.copyfile(gcc_verification / 'report.json', bundle / 'vim-gcc-source-verification.json')
        vim_source = sources / 'vim-source.tar.gz'
        vim_lock = load(Path('src/ports/vim/source_lock.json'))
        if sha_file(vim_source) != vim_lock['codeload_sha256']:
            raise ValueError('Vim source archive differs from lock')
        with tarfile.open(vim_source) as archive:
            root = archive.getmember('vim-' + vim_lock['commit'])
            if not root.isdir() or root.mtime != int(VIM_SOURCE_DATE_EPOCH):
                raise ValueError('Vim source date epoch differs from locked archive')
        ncurses = directory / 'ncurses'
        run('python3', 'scripts/probe_ncursesw.py', '--archive', sources / 'ncurses-6.5.tar.gz',
            '--sdk', sdk / 'sysroot', '--glibc-profile', profile, '--output', ncurses,
            '--build', '--xopen-source', '700', '--no-sigwinch', env=vim_env)
        terminfo = directory / 'terminfo'
        run('python3', 'scripts/build_ncursesw_terminfo.py', '--archive', sources / 'ncurses-6.5.tar.gz',
            '--target-probe', ncurses, '--output', terminfo, env=vim_env)
        vim = directory / 'vim'
        run('python3', 'src/ports/vim/build_probe.py', '--archive', sources / 'vim-source.tar.gz',
            '--sdk', sdk, '--profile', profile, '--ncurses', ncurses, '--output', vim, env=vim_env)
        (bundle / 'vim-build-environment.json').write_text(json.dumps({
            'source_date_epoch': int(VIM_SOURCE_DATE_EPOCH), 'locale': vim_env['LC_ALL'],
            'configure_site': 'disabled', 'inherited_build_selectors': 'removed',
            'scope': 'vim, ncurses, and terminfo build subprocesses',
        }, sort_keys=True) + '\n')
        run('python3', 'src/ports/vim/package.py', '--build', vim, '--ncurses', ncurses,
            '--terminfo', terminfo, '--sdk', sdk, '--profile', profile, '--output', bundle / 'vim.xpk',
            '--revision', os.environ['XOS_RELEASE_REVISION'])
        check = subprocess.run(['python3', 'src/ports/vim/verify_runtime_source.py', '--archive',
                                str(sources / 'vim-source.tar.gz'), '--package', str(bundle / 'vim.xpk')],
                               check=True, stdout=subprocess.PIPE)
        (bundle / 'vim-runtime-source-check.json').write_bytes(check.stdout)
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


def prepare(directory, ports):
    require_committed_source()
    directory.mkdir()
    sources = directory / 'inputs'
    sources.mkdir()
    with (directory / 'port_source.tar').open('wb') as stream:
        subprocess.run(['git', 'archive', 'HEAD', *SOURCE_PATHS], stdout=stream, check=True)
    cmake = directory / CMAKE_ARCHIVE
    download('https://github.com/Kitware/CMake/releases/download/v3.31.8/' + CMAKE_ARCHIVE,
             cmake, CMAKE_SHA256)
    with tarfile.open(cmake) as archive:
        archive.extractall(directory, filter='data')
    locks = [Path('src/ports') / port / 'source_lock.json' for port in (*ports, 'lwip') if port != 'vim']
    if 'vim' in ports:
        locks.append(Path('src/ports/ncurses/source_lock.json'))
    if 'jq' in ports:
        locks.append(Path('src/ports/jq/oniguruma.lock.json'))
    upstream = [load(lock) for lock in locks]
    if 'vim' in ports:
        vim_lock = load(Path('src/ports/vim/source_lock.json'))
        upstream.append({'url': vim_lock['codeload_url'], 'archive': 'vim-source.tar.gz',
                         'sha256': vim_lock['codeload_sha256']})
        gcc = load(Path('src/ports/gcc/source_lock.json'))
        gcc_auth = load(Path('src/ports/gcc/shared_source_auth.json'))
        upstream.extend(({'url': gcc['source_url'], 'archive': gcc['source_archive'], 'sha256': gcc['sha256']},
                         {'url': gcc_auth['signature_url'], 'archive': gcc['source_archive'] + '.sig',
                          'sha256': gcc_auth['signature_sha256']},
                         {'url': gcc_auth['keyring_url'], 'archive': 'gnu-keyring.gpg',
                          'sha256': gcc_auth['keyring_sha256']}))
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
    parser.add_argument('--port', action='append', choices=AVAILABLE_PORTS)
    args = parser.parse_args()
    directory = args.directory.resolve()
    ports = tuple(args.port or PORTS)
    if len(set(ports)) != len(ports):
        parser.error('duplicate port')
    if args.phase == 'prepare':
        prepare(directory, ports)
    else:
        inside(directory, args.ca_generation, ports)


if __name__ == '__main__':
    main()
