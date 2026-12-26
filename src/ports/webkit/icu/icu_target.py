# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bind a locally built static ICU installation to its XOS C/C++ SDK."""

import hashlib
import os
from pathlib import Path
import sys

port = Path(__file__).resolve().parent
sys.path.insert(0, str(port.parents[3] / 'scripts'))
from archive_member_map import read_archive
from glibc_g1_probe import tool_identity
from xypm_format import canonical, require, sha_file
from xypm_sdk_profile import metadata_snapshot, relative_file, target_object, verify_profile


def select_binutils(env, drivers, assembler, linker):
    """Use the verified ELF tools for both GCC subprogram and PATH lookups."""
    directory = drivers / 'binutils'
    directory.mkdir()
    (directory / 'as').symlink_to(assembler)
    (directory / 'ld').symlink_to(linker)
    env.update(COMPILER_PATH=str(directory), PATH=str(directory) + os.pathsep + env['PATH'])


def build_inputs(sdk_build, sdk_profile):
    """Identify the current SDK, toolchain, source lock and build recipe."""
    profile, profile_hash = metadata_snapshot(sdk_profile)
    binding = verify_profile(profile, 'glibc', sdk_build)
    require('cxx_runtime' in profile['features'], 'ICU requires the glibc C/C++ SDK')
    manifest, sdk_hash = metadata_snapshot(sdk_build / 'manifest.json',
                                           profile['sdk_binding']['sdk_manifest_sha256'])
    tools = {}
    for suffix in ('gcc', 'g++', 'ar', 'ranlib', 'ld', 'as'):
        name = 'x86_64-elf-' + suffix
        actual = tool_identity(name)
        require(actual['available'] and actual['version_exit_code'] == 0
                and actual['sha256'] == manifest['tools'][name]['sha256'],
                name + ' differs from the XOS SDK build')
        tools[name] = actual
    lock, lock_hash = metadata_snapshot(port / 'source_lock.json')
    recipe = {name: sha_file(port / name)
              for name in ('build_target.py', 'icu_target.py', 'prepare_target.py', 'xos-compiler')}
    recipe['source_lock.json'] = lock_hash
    inputs = {
        'sdk_tree_sha256': binding['sdk_tree_sha256'], 'sdk_manifest_sha256': sdk_hash,
        'sdk_profile_sha256': profile_hash, 'profile_binding': binding,
        'sources': {name: lock[name] for name in ('archive_sha256', 'signature_sha256', 'keys_sha256')},
        'recipe': recipe, 'tools': {name: actual['sha256'] for name, actual in tools.items()},
        'headers_sha256': lock['headers_sha256'], 'header_count': lock['header_count'],
    }
    return inputs, profile, tools


def installed_receipt(target, inputs):
    """Recompute all consumed paths independently of the target's JSON."""
    prefix = target / 'install'
    include = prefix / 'include'
    for directory in (target, prefix, include):
        require(directory.is_dir() and not directory.is_symlink(), 'invalid ICU directory: ' + str(directory))
    headers = {}
    for path in include.rglob('*'):
        require(not path.is_symlink() and (path.is_dir() or path.is_file()),
                'invalid ICU include entry: ' + str(path))
        if path.is_file():
            headers[path.relative_to(include).as_posix()] = sha_file(path)
    require(len(headers) == inputs['header_count']
            and hashlib.sha256(canonical(headers)).hexdigest() == inputs['headers_sha256'],
            'ICU headers differ from the locked public include tree')
    artifacts = {}
    for component in ('data', 'i18n', 'uc'):
        name = f'lib/libicu{component}.a'
        path = relative_file(prefix, name)
        with read_archive(path) as archive:
            require(archive, 'empty ICU archive: ' + name)
            for member in archive:
                target_object(archive.prefix(member, 64), name + ':' + member)
        artifacts[name] = sha_file(path)
    return {'status': 'static_icu_built', **inputs, 'artifacts': artifacts}


def load_icu_target(target, sdk_build, sdk_profile):
    """Return a verified JSON receipt. The include and lib prefix is target/install."""
    receipt, digest = metadata_snapshot(relative_file(target, 'manifest.json'))
    inputs, _, _ = build_inputs(sdk_build, sdk_profile)
    expected = installed_receipt(target, inputs)
    require(canonical(receipt) == canonical(expected), 'ICU target differs from the SDK, recipe or installation')
    return {**expected, 'manifest_sha256': digest}


def verify_icu_target(target, sdk_build, sdk_profile, receipt):
    """Reopen all inputs and reject a changed target before publishing a consumer."""
    current = load_icu_target(target, sdk_build, sdk_profile)
    require(current == receipt, 'ICU target changed during the build')
