#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise mixed FD/Files/VMA policy staging and production C/C++ consumers."""
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from build_glibc_shared_runtime import stage_resource_profile
from resource_capacity_manifest import (capacity_values, copy_resource_profile, match_dynamic_files_policy,
                                        resource_capacity_manifest_entry,
                                        resource_options_from_manifest, resource_profile_bytes, write_resource_profile)
from user_build import build_users


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    sources = [Path(__file__).relative_to(ROOT).as_posix(),
               'scripts/resource_capacity_manifest.py', 'scripts/build.py', 'scripts/user_build.py',
               'scripts/build_threading_sdk.py', 'scripts/build_glibc_sdk.py',
               'scripts/build_glibc_shared_runtime.py', 'scripts/build_glibc_terminal_support.py',
               'src/kernel/core/vm_areas.hpp', 'src/kernel/core/anonymous_reservations.hpp',
               'src/ports/glibc/sysdeps/xos/getrlimit.c', 'src/ports/glibc/sysdeps/xos/getdtsz.c',
               'src/ports/glibc/sysdeps/xos/xos_file_limits.h',
               'tests/fixtures/file_semantics/descriptor_queries.c',
               'tests/fixtures/glibc_g3/host_aliases.h',
               'tests/fixtures/foundation_memory/vma_capacity.cpp']
    for folder in ('src/shared/include/xos', 'src/ports/glibc/sysdeps/xos/xos'):
        sources += [p.relative_to(ROOT).as_posix() for p in sorted((ROOT / folder).glob('*.h*'))]
    report = {'status': 'failed', 'scope': 'mixed FD/Files/VMA SDK staging and production consumers',
              'guest': 'not_run', 'gnu_build': 'not_run', 'native_build': 'header_staging_only',
              'sources': {name: sha(ROOT / name) for name in sources}, 'results': [], 'commands': []}

    def run(name, command, reject=False):
        report['commands'].append({'name': name, 'argv': [str(v) for v in command]})
        env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:abort_on_error=1')
        result = subprocess.run(command, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (output / (name + '.log')).write_bytes(result.stdout)
        if bool(result.returncode) != reject:
            raise RuntimeError(name + ' returned ' + str(result.returncode))
        report['results'].append({'name': name, 'status': 'passed', 'returncode': result.returncode})
        return result.stdout.decode(errors='replace')

    def rejects(name, operation):
        try:
            operation()
        except ValueError:
            report['results'].append({'name': name, 'status': 'passed'})
        else:
            raise AssertionError('accepted invalid resource policy: ' + name)

    try:
        cc, cxx = os.environ.get('CC', 'cc'), os.environ.get('CXX', 'c++')
        report['tools'] = {name: {'version': subprocess.check_output([tool, '--version'], text=True).splitlines()[0],
                                 'sha256': sha(Path(shutil.which(tool)).resolve())}
                           for name, tool in (('cc', cc), ('cxx', cxx))}
        # The first positional argument remains the F08 descriptor budget.
        positional = capacity_values(512)
        assert positional['XOS_DESCRIPTOR_CAPACITY'] == 512
        assert positional['XOS_FILE_HANDLE_CAPACITY'] == 512
        assert positional['XOS_FILE_DESCRIPTION_CAPACITY'] == 2048
        legacy = resource_capacity_manifest_entry(512)
        assert legacy['file_handles_per_session'] == legacy['file_objects_system'] == 512
        assert legacy['file_descriptions_system'] == 2048
        assert positional['XOS_VMA_ANONYMOUS_CAPACITY'] == 256 and positional['XOS_VMA_OTHER_CAPACITY'] == 512
        report['results'].append({'name': 'descriptor_positional_compatibility', 'status': 'passed'})
        options = {'descriptor_capacity': 256, 'files_handle_capacity': 288, 'files_object_capacity': 512,
                   'files_description_capacity': 1280, 'vma_anonymous_capacity': 512, 'vma_other_capacity': 1024}
        policy = resource_capacity_manifest_entry(**options)
        assert resource_options_from_manifest(policy) == options
        assert policy['file_handles_per_session'] == 288
        assert policy['file_descriptions_system'] == 1280 and policy['file_objects_system'] == 512
        assert policy['kernel_limits_query']['mode'] == 1 and policy['extended_thread_profile']['maximum'] == 128
        sysroot = output / 'sysroot'
        installed = write_resource_profile(sysroot / 'usr/include', **options)
        (output / 'policy.json').write_text(json.dumps(policy, indent=2) + '\n')
        staged = output / 'gnu_include'
        binding = stage_resource_profile({'resource_capacity': policy}, sysroot, staged)
        assert binding['resource_capacity'] == policy and binding['resource_profile_sha256'] == sha(installed)
        # Simulate the actual source-header overlay before restoring SDK policy.
        native = output / 'native_include'
        (native / 'xos').mkdir(parents=True)
        shutil.copyfile(ROOT / 'src/shared/include/xos/resource_profile.h', native / 'xos/resource_profile.h')
        restored = copy_resource_profile(sysroot / 'usr/include', native)
        assert restored.read_bytes() == installed.read_bytes() == (staged / 'xos/resource_profile.h').read_bytes()
        report['results'].append({'name': 'gnu_and_native_overlay_preserve_all_budgets', 'status': 'passed'})

        # Byte receipts emitted by the last four-macro generator at 18a189db.
        legacy_hashes = {
            256: '96ca4eaa804e036c1a48e04181af1cc245d8d5dd4b039cb469a624c4c4ac8cf6',
            512: 'f35b47971e9d45551a35d828ec50ed6034ff16d7d240eb32eef3622abe8cf9fa',
        }
        for fd, expected in legacy_hashes.items():
            legacy_sysroot = output / f'legacy_{fd}'
            legacy_path = write_resource_profile(legacy_sysroot / 'usr/include', fd)
            legacy_bytes = resource_profile_bytes(fd, legacy=True)
            assert hashlib.sha256(legacy_bytes).hexdigest() == expected
            legacy_path.write_bytes(legacy_bytes)
            legacy_stage = output / f'legacy_stage_{fd}'
            metadata = {'resource_capacity': resource_capacity_manifest_entry(fd)}
            receipt = stage_resource_profile(metadata, legacy_sysroot, legacy_stage)
            canonical = legacy_stage / 'xos/resource_profile.h'
            assert receipt['resource_profile_sha256'] == sha(canonical)
            assert canonical.read_bytes() == resource_profile_bytes(fd)
            assert copy_resource_profile(legacy_stage, output / f'legacy_pic_{fd}').read_bytes() == canonical.read_bytes()
            assert legacy_path.read_bytes() == legacy_bytes
            report['results'].append({'name': f'legacy_four_macro_profile_{fd}', 'status': 'passed'})
            for macro in ('DESCRIPTOR_CAPACITY', 'FILE_OBJECT_CAPACITY', 'VMA_ANONYMOUS_CAPACITY', 'VMA_OTHER_CAPACITY'):
                define = f'#define XOS_{macro} '.encode()
                legacy_path.write_bytes(legacy_bytes.replace(define, define + b'1', 1))
                rejects(f'legacy_{fd}_changed_{macro}', lambda: stage_resource_profile(
                    metadata, legacy_sysroot, legacy_stage))
            legacy_path.write_bytes(legacy_bytes)

        rejects('legacy_header_with_independent_files_budget', lambda: stage_resource_profile(
            {'resource_capacity': resource_capacity_manifest_entry(256, files_handle_capacity=288)},
            output / 'legacy_256', output / 'legacy_wrong_files'))
        # Exact five-macro receipt from de7ce45b: independent handles and
        # objects, with the old FD-derived description ceiling.
        previous_options = dict(options, files_description_capacity=1024)
        previous_bytes = resource_profile_bytes(**previous_options, legacy_descriptions=True)
        assert hashlib.sha256(previous_bytes).hexdigest() == '4d46ac1c55e029a73c594db4f1ca83c577cac0c2a672f0914a2bd0b714934c31'
        previous_sysroot = output / 'previous_sysroot'
        previous_path = write_resource_profile(previous_sysroot / 'usr/include', **previous_options)
        previous_path.write_bytes(previous_bytes)
        previous_policy = resource_capacity_manifest_entry(**previous_options)
        previous_receipt = stage_resource_profile({'resource_capacity': previous_policy}, previous_sysroot,
                                                  output / 'previous_staging')
        assert previous_receipt['resource_capacity'] == previous_policy
        rejects('old_header_cannot_declare_independent_descriptions', lambda: stage_resource_profile(
            {'resource_capacity': policy}, previous_sysroot, output / 'previous_wrong_descriptions'))
        rejects('legacy_four_macros_cannot_encode_independent_descriptions',
                lambda: resource_profile_bytes(256, files_description_capacity=1280, legacy=True))
        rejects('legacy_five_macros_cannot_encode_independent_descriptions',
                lambda: resource_profile_bytes(**options, legacy_descriptions=True))
        report['results'].append({'name': 'legacy_five_macro_profile_preserves_derived_descriptions', 'status': 'passed'})
        default = resource_capacity_manifest_entry()
        assert default['file_descriptions_system'] == 1024
        rejects('dynamic_c_256_native_288', lambda: match_dynamic_files_policy(default, policy))
        rejects('dynamic_c_288_native_256', lambda: match_dynamic_files_policy(policy, default))
        native_policy = resource_capacity_manifest_entry(512, files_handle_capacity=288, files_description_capacity=1280)
        native_options = match_dynamic_files_policy(policy, native_policy)
        assert native_options == resource_options_from_manifest(native_policy)
        report['results'].append({'name': 'dynamic_matching_files_allows_independent_fd_and_vma', 'status': 'passed'})
        bad_native = dict(native_policy, file_descriptions_system=2049)
        rejects('dynamic_rejects_invalid_native_policy', lambda: match_dynamic_files_policy(policy, bad_native))
        other_descriptions = dict(native_policy, file_descriptions_system=1024)
        rejects('dynamic_rejects_different_service_descriptions',
                lambda: match_dynamic_files_policy(policy, other_descriptions))
        rejects('dynamic_rejects_different_native_descriptions',
                lambda: match_dynamic_files_policy(other_descriptions, policy))
        other_objects = resource_capacity_manifest_entry(256, files_handle_capacity=288, files_object_capacity=256,
                                                        files_description_capacity=1280)
        rejects('dynamic_c_256_objects_native_512', lambda: match_dynamic_files_policy(other_objects, native_policy))
        rejects('dynamic_c_512_objects_native_256', lambda: match_dynamic_files_policy(native_policy, other_objects))

        class stop_before_assembler(Exception):
            pass

        def stop(command):
            assert command[0] == 'profile_test_nasm'
            raise stop_before_assembler

        native_output = output / 'ordinary_staging'
        try:
            build_users(ROOT, native_output, 'profile_test_nasm', stop, 'mixed-resource-header-check', **options)
        except stop_before_assembler:
            pass
        else:
            raise AssertionError('native builder did not reach its first assembler')
        assert (native_output / 'sdk/include/xos/resource_profile.h').read_bytes() == installed.read_bytes()
        report['results'].append({'name': 'ordinary_native_builder_real_header_staging', 'status': 'passed'})

        overlay = ROOT / 'src/ports/glibc/sysdeps/xos'
        queries = output / 'queries'
        run('mixed_libc_compile', [cc, '-std=c11', '-D_GNU_SOURCE', '-O2', '-Wall', '-Wextra', '-Werror',
            '-D__getrlimit=xos_test_getrlimit', '-D__getdtablesize=xos_test_getdtablesize',
            '-include', ROOT / 'tests/fixtures/glibc_g3/host_aliases.h',
            '-I', staged, '-I', overlay, overlay / 'getrlimit.c', overlay / 'getdtsz.c',
            ROOT / 'tests/fixtures/file_semantics/descriptor_queries.c', '-o', queries])
        assert 'descriptors=256 file_objects=512 files_handles=288 files_descriptions=1280' in run('mixed_libc_queries', [queries])
        for sanitized in (False, True):
            label = 'mixed_vma' + ('_sanitized' if sanitized else '')
            binary = output / label
            flags = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer'] if sanitized else []
            run(label + '_compile', [cxx, '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Wconversion',
                '-Wshadow', '-Werror', '-I', ROOT, '-I', ROOT / 'src/kernel/include', '-I', native,
                '-I', ROOT / 'src/shared/include', *flags,
                ROOT / 'tests/fixtures/foundation_memory/vma_capacity.cpp', '-o', binary])
            run(label, [binary])

        probe = output / 'profile.c'
        probe.write_text('#include <xos/resource_capacity.h>\nint main(void) { return 0; }\n')
        for macro in ('XOS_DESCRIPTOR_CAPACITY', 'XOS_FILE_OBJECT_CAPACITY', 'XOS_FILE_HANDLE_CAPACITY',
                      'XOS_FILE_DESCRIPTION_CAPACITY', 'XOS_VMA_ANONYMOUS_CAPACITY', 'XOS_VMA_OTHER_CAPACITY'):
            text = run('conflict_' + macro.lower(), [cc, '-std=c11', '-fsyntax-only', '-D' + macro + '=32',
                '-I', native, '-I', ROOT / 'src/shared/include', probe], reject=True)
            assert 'conflicting XOS resource profile' in text
        for key in ('descriptors',):
            invalid = copy.deepcopy(policy)
            invalid[key] = 512
            rejects('manifest_mismatch_' + key, lambda: resource_options_from_manifest(invalid))
        invalid = copy.deepcopy(policy)
        invalid['file_objects_system'] = 256
        rejects('files_object_budget_header_mismatch', lambda: stage_resource_profile(
            {'resource_capacity': invalid}, sysroot, output / 'object_mismatch_include'))
        for invalid_budget in (31, 513, True, '512', 512.0):
            rejects('invalid_files_object_budget_' + repr(invalid_budget),
                    lambda: capacity_values(files_object_capacity=invalid_budget))
        invalid = copy.deepcopy(policy)
        invalid['file_descriptions_system'] = 1024
        rejects('files_description_budget_header_mismatch', lambda: stage_resource_profile(
            {'resource_capacity': invalid}, sysroot, output / 'description_mismatch_include'))
        invalid = copy.deepcopy(policy)
        del invalid['file_descriptions_system']
        rejects('missing_files_description_budget', lambda: resource_options_from_manifest(invalid))
        for invalid_budget in (31, 2049, True, '1280', 1280.0):
            rejects('invalid_files_description_budget_' + repr(invalid_budget),
                    lambda: capacity_values(files_description_capacity=invalid_budget))
        for bound in (32, 2048):
            assert capacity_values(files_description_capacity=bound)['XOS_FILE_DESCRIPTION_CAPACITY'] == bound
        invalid = copy.deepcopy(policy)
        del invalid['file_handles_per_session']
        rejects('missing_files_handle_budget', lambda: resource_options_from_manifest(invalid))
        for invalid_budget in (31, 513, True, '288', 288.0):
            rejects('invalid_files_handle_budget_' + repr(invalid_budget),
                    lambda: capacity_values(files_handle_capacity=invalid_budget))
        invalid = copy.deepcopy(policy)
        invalid['file_handles_per_session'] = 256
        rejects('files_handle_budget_header_mismatch', lambda: stage_resource_profile(
            {'resource_capacity': invalid}, sysroot, output / 'handle_mismatch_include'))
        for key in ('anonymous_fragments', 'other_fragments'):
            invalid = copy.deepcopy(policy)
            del invalid['virtual_memory'][key]
            rejects('missing_manifest_' + key, lambda: resource_options_from_manifest(invalid))
        rejects('missing_sdk_profile', lambda: copy_resource_profile(output / 'absent', native))
        original = installed.read_bytes()
        installed.write_text('/* wrong SDK profile */\n')
        rejects('sdk_header_manifest_mismatch', lambda: stage_resource_profile(
            {'resource_capacity': policy}, sysroot, output / 'mismatch_include'))
        installed.write_bytes(original)

        builders = [('build.py', []),
                    ('build_glibc_sdk.py', ['--archive', 'absent', '--output', 'absent_output']),
                    ('build_threading_sdk.py', ['--newlib-prefix', 'absent'])]
        for builder, required in builders:
            for option, invalid, message in (('--descriptor-capacity', '33', 'multiple of 32'),
                                             ('--files-handle-capacity', '513', '32..512'),
                                             ('--files-object-capacity', '513', '32..512'),
                                             ('--files-description-capacity', '2049', '32..2048'),
                                             ('--vma-anonymous-capacity', '31', '32..4096'),
                                             ('--vma-other-capacity', '4097', '32..4096')):
                text = run(builder[:-3] + option, [sys.executable, ROOT / 'scripts' / builder,
                    *required, option, invalid], reject=True)
                assert message in text
        assert report['sources'] == {name: sha(ROOT / name) for name in sources}
        report['status'] = 'passed'
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS mixed FD256/Files288/descriptions1280/VMA512/1024: real SDK staging, GNU/PIC profile binding, libc queries, VMA lifecycle and negative controls')


if __name__ == '__main__':
    main()
