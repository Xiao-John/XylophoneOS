# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Bind XML and Skia to the SDK selected by the ClarkE software build."""

from pathlib import Path
import sys

port = Path(__file__).resolve().parent
root = port.parents[2]
sys.path.insert(0, str(port / 'icu'))
from icu_target import load_icu_target, select_binutils, verify_icu_target
from archive_member_map import read_archive
from xypm_format import require, sha_file
from xypm_sdk_profile import metadata_snapshot, relative_file, target_object, verify_profile


def sdk_inputs(args, locked_tree):
    """Use the historical tree unless an independently verified ICU build is supplied."""
    if args.icu_target is not None:
        target = load_icu_target(args.icu_target, args.sdk_build, args.sdk_profile)
        profile, _ = metadata_snapshot(args.sdk_profile, target['sdk_profile_sha256'])
        return profile, target['profile_binding'], {'icu_target': target}
    profile, _ = metadata_snapshot(args.sdk_profile)
    binding = verify_profile(profile, 'glibc', args.sdk_build)
    require('cxx_runtime' in profile['features'] and binding['sdk_tree_sha256'] == locked_tree,
            'expected the historical WebKit SDK or an explicit --icu-target')
    return profile, binding, {}


def verify_sdk_inputs(args, binding, selected):
    if selected:
        verify_icu_target(args.icu_target, args.sdk_build, args.sdk_profile, selected['icu_target'])
    else:
        profile, _ = metadata_snapshot(args.sdk_profile)
        require(verify_profile(profile, 'glibc', args.sdk_build) == binding, 'SDK binding changed during build')


def font_manifest(target, binding, selected):
    """Verify the consumed FreeType library and the complete QtBase header tree."""
    qualified, digest = metadata_snapshot(root / 'docs/reports/clarke_webcore_font_stack_20261126/target_inputs.json')
    record, actual = metadata_snapshot(relative_file(target, 'manifest.json'), None if selected else digest)
    require(record['status'] == 'target_font_stack_linked'
            and record['profile_binding']['sdk_tree_sha256'] == binding['sdk_tree_sha256'],
            'FreeType and Skia must use the same SDK')
    if selected:
        icu = selected['icu_target']
        locks = {name: sha_file(root / name) for name in ('src/ports/qt6/source_lock.json',
                                                          'src/ports/webkit/source_lock.json')}
        qt, _ = metadata_snapshot(root / 'src/ports/qt6/source_lock.json')
        expected = {
            'profile_binding': binding, 'sdk_manifest_sha256': icu['sdk_manifest_sha256'],
            'icu_target': icu, 'source_locks': locks, 'qtbase_archive_sha256': qt['sha256'],
            'recipe_sha256': sha_file(port / 'fonts/build_target.py'),
            'fixture_sha256': sha_file(root / 'tests/fixtures/webkit/font_stack.cpp'),
            'driver_sha256': sha_file(port / 'icu/xos-compiler'),
            'target_tools': {name.removeprefix('x86_64-elf-'): value for name, value in icu['tools'].items()},
        }
        for key, value in expected.items():
            require(record.get(key) == value, 'FreeType input differs: ' + key)
    headers = 'prefix/include/freetype2/'
    locked = {name: value for name, value in qualified['artifacts'].items() if name.startswith(headers)}
    require(locked and {name: value for name, value in record['artifacts'].items()
                        if name.startswith(headers)} == locked, 'FreeType header receipt differs')
    tree = {}
    for path in (target / headers).rglob('*'):
        require(not path.is_symlink() and (path.is_file() or path.is_dir()), 'invalid FreeType header entry')
        if path.is_file():
            name = path.relative_to(target).as_posix()
            tree[name] = sha_file(relative_file(target, name))
    require(tree == locked, 'FreeType headers differ from the QtBase installation')
    name = 'prefix/lib/libfreetype.a'
    library = relative_file(target, name)
    require(sha_file(library) == record['artifacts'][name], 'FreeType library differs from its receipt')
    with read_archive(library) as members:
        require(members, 'empty FreeType archive')
        for member in members:
            target_object(members.prefix(member, 64), 'FreeType: ' + member)
    return actual
