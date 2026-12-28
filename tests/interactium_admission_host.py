#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise production desktop admission/control and the existing window regressions.

The control test models sys81/sys90 ownership. It is not a kernel, target-SDK,
Pumpkin guest, or QEMU claim; those require the separately bound guest run.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.relative_to(ROOT / 'build')
    out.mkdir(parents=True, exist_ok=False)
    compiler = shutil.which('g++')
    if compiler is None:
        raise SystemExit('host g++ is required')
    includes = ['-Isrc/shared/include', '-Isrc/user/include']
    warnings = ['-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow']
    common = [compiler, '-std=c++20', *warnings, *includes]
    model = [f'src/user/interactium/{name}.cpp' for name in
             ('window_manager', 'service', 'dispatcher', 'service_loop')]
    tests = ('interactium_admission_test', 'interactium_control_test',
             'interactium_model_test', 'interactium_transport_test',
             'interactium_demo_host_test', 'interactium_file_drag_test', 'interactium_shell_windows_test',
             'interactium_clipboard_test', 'interactium_appearance_test', 'mobius_multiwindow_host')
    sources = {'tests/interactium_admission_host.py'}
    source_hashes = {name: digest(ROOT / name) for name in sources}
    report = {'status': 'failed', 'scope': 'host production state machines and ownership model',
              'cases': [], 'syntax': [], 'guest': 'not_run', 'target_sdk': 'not_run',
              'qt_ssg_multi_session_target_compile': 'not_run; final matching Qt/SDK required',
              'leak_sanitizer': 'not_run; detect_leaks=0, host ptrace cannot enumerate LSan threads'}
    commands = []
    # Apple Clang emits the selected SDK metadata even with -MM. Record
    # that exact file separately and still reject unrelated external paths.
    sdk_settings = None
    if sys.platform == 'darwin':
        sdk_path = subprocess.check_output(['xcrun', '--show-sdk-path'], text=True).strip()
        sdk_settings = (Path(sdk_path) / 'SDKSettings.json').resolve(strict=True)
        report['host_sdk_settings_sha256'] = digest(sdk_settings)

    def run(command, log, env=None):
        commands.append(command)
        with (out / log).open('ab') as stream:
            subprocess.run(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT,
                           check=True, env=env)

    def bind_dependencies(command, units):
        result = subprocess.check_output([*command, '-MM', '-MT', 'dependency', *units], cwd=ROOT, text=True)
        for line in result.replace('\\\n', ' ').splitlines():
            for filename in shlex.split(line.split(':', 1)[1]):
                path = (ROOT / filename).resolve(strict=True)
                if path == sdk_settings:
                    continue
                name = path.relative_to(ROOT).as_posix()
                current = digest(path)
                if name in source_hashes and source_hashes[name] != current:
                    raise ValueError('source changed during qualification: ' + name)
                sources.add(name)
                source_hashes[name] = current

    try:
        run([compiler, '--version'], 'compiler_version.txt')
        for test in tests:
            units = [f'tests/{test}.cpp', *model]
            if test == 'interactium_control_test':
                units.append('src/user/sdk/launch_control.cpp')
            bind_dependencies(common, units)
            for sanitized in (False, True):
                name = test + ('_sanitize' if sanitized else '_ordinary')
                binary = out / name
                flags = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if sanitized else []
                run([*common, *flags, *units, '-o', str(binary)], name + '.build.log')
                env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
                           UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1') if sanitized else None
                run([str(binary)], name + '.run.log', env)
                output = (out / (name + '.run.log')).read_text()
                report['cases'].append({'name': test, 'sanitized': sanitized, 'status': 'passed',
                                        'markers': re.findall(r'^.*(?:PASSED=\d+|checks).*$', output, re.M),
                                        'log': name + '.run.log'})
        syntax = [
            ('interactium_service', 'src/user/programs/interactium_service.cpp', []),
            ('interactium_client', 'src/user/programs/interactium_client.cpp', []),
            ('xsh', 'src/user/programs/supervisor.cpp', []),
            ('dynamic_spawn', 'src/user/loader/dynamic/spawn.cpp', []),
            ('aurora_session', 'src/ports/aurora_desktop/session.cpp', []),
            ('ssg_session', 'src/user/apps/ssg_session.cpp', []),
            ('pumpkin_login_desktop', 'src/user/pumpkin/native_login.cpp',
             ['-DXOS_PUMPKIN_USER_LOGIN=1', '-DXOS_PUMPKIN_MOBIUS=1', '-DXOS_PUMPKIN_USER_RESOURCE=1']),
        ]
        for name, unit, defines in syntax:
            options = [*common, '-ffreestanding', '-fno-exceptions', '-fno-rtti',
                       '-fno-threadsafe-statics', '-fno-use-cxa-atexit', *defines]
            if sys.platform == 'darwin' and name == 'xsh':
                # The Darwin extension syscall(int, ...) would mask the XOS SDK.
                options.append('-D_POSIX_C_SOURCE=200809L')
            bind_dependencies(options, [unit])
            run([*options, '-fsyntax-only', unit], name + '.syntax.log')
            report['syntax'].append({'name': name, 'source': unit, 'status': 'passed'})
        for name, expected in source_hashes.items():
            if digest(ROOT / name) != expected:
                raise ValueError('source changed during qualification: ' + name)
        if sdk_settings and digest(sdk_settings) != report['host_sdk_settings_sha256']:
            raise ValueError('host SDK metadata changed during qualification')
        report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (out / 'commands.json').write_text(json.dumps(commands, indent=2) + '\n')
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
        manifest = {'version': 1, 'files': {}, 'external_bindings': {
            'source_files': dict(sorted(source_hashes.items())),
            'compiler': {'path': compiler, 'sha256': digest(Path(compiler))}}}
        for path in sorted(out.iterdir()):
            if path.name == 'manifest.json' or path.is_dir():
                continue
            manifest['files'][path.name] = digest(path)
        (out / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print('PASS desktop admission:', len(report['cases']), 'ordinary/sanitized suites;',
          len(report['syntax']), 'strict syntax profiles')


if __name__ == '__main__':
    main()
