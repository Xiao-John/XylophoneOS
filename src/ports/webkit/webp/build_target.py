#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build static WebP for XOS, optionally with the mux library and memory probe."""

import argparse
from hashlib import sha256
from io import BytesIO
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[3]
sys.path.insert(0, str(PORT))
sys.path.insert(0, str(PORT.parent / 'icu'))
from mux_target import build_inputs, fixture, installed_files, mux_probe, wrapper
from glibc_g1_probe import clean_build_environment
from icu_target import select_binutils
from xypm_format import canonical, require, sha_file

BUILD_PROGRAMS = ('ANIM_UTILS', 'CWEBP', 'DWEBP', 'GIF2WEBP', 'IMG2WEBP', 'VWEBP',
                  'WEBPINFO', 'WEBPMUX', 'EXTRAS')


def build_options(with_mux):
    return ['-DBUILD_SHARED_LIBS=OFF', '-DWEBP_USE_THREAD=ON',
            '-DWEBP_BUILD_LIBWEBPMUX=' + ('ON' if with_mux else 'OFF'),
            *[f'-DWEBP_BUILD_{name}=OFF' for name in BUILD_PROGRAMS]]


def build(args):
    inputs, lock, profile, tools = build_inputs(args.sdk_build, args.sdk_profile, args.with_mux)
    archive = args.archive.read_bytes()
    require(len(archive) == lock['archive_bytes'] and sha256(archive).hexdigest() == lock['sha256'],
            'WebP release archive differs from the source lock')
    out = args.output
    if out.is_relative_to(args.sdk_build) or out.is_relative_to(ROOT / 'src'):
        raise ValueError('WebP output must be outside the source and SDK')
    out.mkdir(parents=True)
    source = out / lock['archive_root']
    prefix = out / 'prefix'
    work = out / 'cmake'
    with tarfile.open(fileobj=BytesIO(archive), mode='r:gz') as release:
        release.extractall(out, filter='data')
    for name, digest in lock['notices'].items():
        require(sha_file(source / name) == digest, 'WebP upstream notice changed: ' + name)

    cc = out / 'cc'
    cc.symlink_to(wrapper)
    sdk = args.sdk_build / 'sysroot'
    env, _ = clean_build_environment(os.environ)
    select_binutils(env, out, tools['as']['path'], tools['ld']['path'])
    env.update(LC_ALL='C', TMPDIR=str(out), XOS_ICU_SDK=str(sdk), XOS_ICU_CC=tools['gcc']['path'])

    def run(stage, command):
        with (out / (stage + '.log')).open('w') as log:
            subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)

    patch = PORT / 'xos_pthread_flags.patch'
    run('patch', ['patch', '--batch', '--fuzz=0', '-p1', '-d', source, '-i', patch])
    run('configure', ['cmake', '-S', source, '-B', work, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                      '-DCMAKE_SYSTEM_NAME=XOS', '-DCMAKE_SYSTEM_PROCESSOR=x86_64',
                      '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY', f'-DCMAKE_SYSROOT={sdk}',
                      f'-DCMAKE_C_COMPILER={cc}', f'-DCMAKE_AR={tools["ar"]["path"]}',
                      f'-DCMAKE_RANLIB={tools["ranlib"]["path"]}', f'-DCMAKE_INSTALL_PREFIX={prefix}',
                      '-DCMAKE_INSTALL_LIBDIR=lib', *build_options(args.with_mux)])
    if '#define WEBP_USE_THREAD 1' not in (work / 'src/webp/config.h').read_text().splitlines():
        raise ValueError('WebP target configuration did not retain pthread support')
    run('build', ['cmake', '--build', work, '--parallel', str(args.jobs)])
    run('install', ['cmake', '--install', work])
    notices = prefix / 'share/licenses/libwebp'
    notices.mkdir(parents=True)
    for name in lock['notices']:
        shutil.copyfile(source / name, notices / name)
    files = installed_files(prefix, inputs, tools['nm']['path'])
    receipt = {'status': 'static_webp_installed', **inputs, 'files': files}
    if args.with_mux:
        cxx = out / 'cxx'
        cxx.symlink_to(wrapper)
        includes = out / 'includes.txt'
        includes.write_text('\n'.join(profile['sdk_binding']['cxx_runtime']['include_directories']) + '\n')
        env.update(XOS_ICU_CXX=tools['g++']['path'], XOS_ICU_CXX_INCLUDES=str(includes))
        libraries = [prefix / 'lib' / name for name in
                     ('libwebpmux.a', 'libwebpdemux.a', 'libwebp.a', 'libsharpyuv.a')]
        run('probe', [cxx, '-std=c++20', '-Os', '-I', prefix / 'include', fixture, *libraries,
                      '-Wl,--gc-sections', '-o', out / 'webp_mux.elf'])
        receipt.update(mux_probe(out))
        require(installed_files(prefix, inputs, tools['nm']['path']) == files,
                'WebP installation changed while linking the probe')
    require(sha_file(args.archive) == inputs['archive_sha256']
            and build_inputs(args.sdk_build, args.sdk_profile, args.with_mux)[0] == inputs,
            'WebP inputs changed during the build')
    (out / 'manifest.json').write_bytes(canonical(receipt))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('archive', 'sdk-build', 'sdk-profile', 'output'):
        parser.add_argument('--' + name, type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument('--jobs', type=int, default=2)
    parser.add_argument('--with-mux', action='store_true', help='also install libwebpmux and link the XOS probe')
    options = parser.parse_args()
    if options.jobs < 1:
        parser.error('--jobs must be positive')
    build(options)
