#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build WebCore's pthread-enabled SQLite amalgamation and an XOS memory probe."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

port = Path(__file__).resolve().parent
root = port.parents[3]
sys.path.insert(0, str(root / 'scripts'))
sys.path.insert(0, str(port.parent / 'icu'))
from archive_member_map import read_archive
from build_cpython_sqlite import digest, safe_extract
from build_glibc_program import verify_elf
from glibc_g1_probe import clean_build_environment, tool_identity
from icu_target import select_binutils
from xypm_format import canonical, require, sha_file
from xypm_sdk_profile import metadata_snapshot, relative_file, strong_undefined_symbols, verify_profile

lock_path = root / 'src/ports/cpython/sqlite/sqlite_lock.json'
fixture = root / 'tests/fixtures/webkit/sqlite_memory.cpp'
wrapper = port.parent / 'icu/xos-compiler'
compile_flags = ('-std=c17', '-O2', '-ffunction-sections', '-fdata-sections',
                 '-DSQLITE_OS_UNIX=1', '-DSQLITE_THREADSAFE=1', '-DSQLITE_OMIT_LOAD_EXTENSION=1',
                 '-DSQLITE_TEMP_STORE=3', '-DSQLITE_MAX_MMAP_SIZE=0')
mutex_symbols = {'pthread_mutex_lock', 'pthread_mutex_trylock', 'pthread_mutex_unlock'}


def check_release(archive, license_file, lock):
    require(archive.stat().st_size == lock['archive_bytes'], 'SQLite archive size mismatch')
    require(digest(archive) == lock['sha256'], 'SQLite archive SHA-256 mismatch')
    require(digest(archive, 'sha3_256') == lock['sha3_256'], 'SQLite archive SHA3-256 mismatch')
    require(sha_file(license_file) == lock['license_sha256'], 'SQLite license mismatch')


def inputs(args):
    lock, lock_hash = metadata_snapshot(lock_path)
    license_file = relative_file(root, lock['license_file'])
    check_release(args.archive, license_file, lock)
    profile, profile_hash = metadata_snapshot(args.sdk_profile)
    binding = verify_profile(profile, 'glibc', args.sdk_build)
    require({'threads', 'cxx_runtime'} <= set(profile['features']), 'SQLite requires the glibc C/C++ thread SDK')
    manifest, sdk_hash = metadata_snapshot(args.sdk_build / 'manifest.json',
                                           profile['sdk_binding']['sdk_manifest_sha256'])
    require(not mutex_symbols.intersection(manifest['stub_functions']), 'SQLite needs working pthread mutexes')
    tools = {}
    for suffix in ('gcc', 'g++', 'ar', 'ld', 'as'):
        name = 'x86_64-elf-' + suffix
        tool = tool_identity(name)
        require(tool['available'] and tool['version_exit_code'] == 0
                and tool['sha256'] == manifest['tools'][name]['sha256'], name + ' differs from the SDK')
        tools[suffix] = tool
    receipt = {
        'version': lock['version'], 'source_lock_sha256': lock_hash, 'archive_sha256': lock['sha256'],
        'archive_sha3_256': lock['sha3_256'], 'license_sha256': lock['license_sha256'],
        'builder_sha256': sha_file(__file__), 'compiler_wrapper_sha256': sha_file(wrapper),
        'extractor_sha256': sha_file(root / 'scripts/build_cpython_sqlite.py'),
        'binutils_selector_sha256': sha_file(port.parent / 'icu/icu_target.py'),
        'fixture_sha256': sha_file(fixture), 'sdk_manifest_sha256': sdk_hash,
        'sdk_profile_sha256': profile_hash, 'profile_binding': binding,
        'target_tools': {name: info['sha256'] for name, info in tools.items()},
        'compile_flags': list(compile_flags),
    }
    return receipt, lock, license_file, profile, tools


def check_library(library, obj):
    with read_archive(library) as members:
        require(list(members) == ['sqlite3.o'] and members.member_digest('sqlite3.o') == sha_file(obj),
                'SQLite archive differs from the compiled amalgamation')
        symbols = strong_undefined_symbols(members['sqlite3.o'], 'SQLite')
        require(mutex_symbols <= symbols, 'SQLite object lacks pthread mutex references')


def build(args):
    receipt, lock, license_file, profile, tools = inputs(args)
    output = args.output
    require(not output.is_relative_to(args.sdk_build) and not output.is_relative_to(root / 'src'),
            'SQLite output must be outside the SDK and source')
    output.mkdir(parents=True, exist_ok=False)
    with TemporaryDirectory(dir=output) as directory:
        work = Path(directory)
        archive = work / lock['archive']
        shutil.copyfile(args.archive, archive)
        check_release(archive, license_file, lock)
        source = work / 'source'
        safe_extract(archive, source, archive.name.removesuffix('.tar.gz'))
        archive.unlink()
        require((source / 'VERSION').read_text().strip() == lock['version']
                and lock['upstream_checkin'] in (source / 'sqlite3.h').read_text(), 'SQLite checkout mismatch')
        prefix = work / 'prefix'
        include = prefix / 'include'
        library = prefix / 'lib/libsqlite3.a'
        notice = prefix / 'share/licenses/sqlite/UPSTREAM_LICENSE.md'
        for path in (include, library.parent, notice.parent):
            path.mkdir(parents=True)
        for header in ('sqlite3.h', 'sqlite3ext.h'):
            shutil.copyfile(source / header, include / header)
        shutil.copyfile(license_file, notice)

        env, _ = clean_build_environment(os.environ)
        select_binutils(env, work, tools['as']['path'], tools['ld']['path'])
        for driver in ('cc', 'cxx'):
            (work / driver).symlink_to(wrapper)
        includes = work / 'includes.txt'
        includes.write_text('\n'.join(profile['sdk_binding']['cxx_runtime']['include_directories']) + '\n')
        env.update(LC_ALL='C', TMPDIR=str(work), XOS_ICU_SDK=str(args.sdk_build / 'sysroot'),
                   XOS_ICU_CC=tools['gcc']['path'], XOS_ICU_CXX=tools['g++']['path'],
                   XOS_ICU_CXX_INCLUDES=str(includes))
        obj = work / 'sqlite3.o'
        probe = work / 'sqlite_memory.elf'
        subprocess.run([work / 'cc', *compile_flags, '-c', 'sqlite3.c', '-o', obj], cwd=source, env=env, check=True)
        subprocess.run([tools['ar']['path'], 'rcsD', library, obj], cwd=work, env=env, check=True)
        check_library(library, obj)
        subprocess.run([work / 'cxx', '-std=c++20', '-O2', '-I', include, fixture, library,
                        '-Wl,--gc-sections', '-o', probe], cwd=work, env=env, check=True)
        verify_elf(probe)
        require(inputs(args)[0] == receipt, 'SQLite build inputs changed')
        require(sha_file(notice) == receipt['license_sha256'], 'installed SQLite license mismatch')
        artifacts = {path.relative_to(work).as_posix(): sha_file(path)
                     for path in (library, include / 'sqlite3.h', include / 'sqlite3ext.h', notice, probe)}
        receipt.update(status='target_sqlite_linked', artifacts=artifacts, guest_qualification='not_run')
        prefix.rename(output / 'prefix')
        probe.rename(output / probe.name)
    (output / 'manifest.json').write_bytes(canonical(receipt))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('sdk-build', 'sdk-profile', 'archive', 'output'):
        parser.add_argument('--' + name, required=True, type=lambda value: Path(value).resolve())
    build(parser.parse_args())
