#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production Mobius session model, client and wire on the host."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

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
    compiler = shutil.which('c++')
    if compiler is None:
        raise SystemExit('host c++ is required')
    common = [compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
              '-I', 'src/shared/include', '-I', 'src/user/include']
    units = {'model': 'tests/mobius_session_model_test.cpp', 'client': 'tests/mobius_session_client_test.cpp'}
    dependencies = subprocess.check_output([*common, '-MM', *units.values()],
                                           cwd=ROOT, text=True)
    paths = {'tests/mobius_session_host.py'}
    for line in dependencies.replace('\\\n', ' ').splitlines():
        paths.update(shlex.split(line.split(':', 1)[1]))
    sources = {name: digest(ROOT / name) for name in sorted(paths)}
    report = {'status': 'failed', 'scope': 'host production model, wire and client with simulated syscalls', 'cases': [],
              'guest': 'not_run', 'qt': 'not_run', 'kernel_ipc': 'not_run',
              'leak_sanitizer': 'not_run; detect_leaks=0', 'sources': sources}
    commands = []

    def run(command, log, env=None):
        commands.append(command)
        with (out / log).open('wb') as stream:
            result = subprocess.run(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT,
                                    env=env)
        if result.returncode:
            print((out / log).read_text(errors='replace'), flush=True)
            result.check_returncode()

    try:
        run([compiler, '--version'], 'compiler_version.txt')
        for suite, unit in units.items():
            for sanitized in (False, True):
                mode = 'sanitize' if sanitized else 'ordinary'
                name = suite + '.' + mode
                binary = out / name
                flags = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if sanitized else []
                run([*common, *flags, unit, '-o', str(binary)], name + '.build.log')
                env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
                           UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1') if sanitized else None
                run([str(binary)], name + '.run.log', env)
                match = re.search(r'^MOBIUS_SESSION_CHECKS=(\d+)$', (out / (name + '.run.log')).read_text(), re.M)
                if not match:
                    raise ValueError('missing production test completion marker')
                report['cases'].append({'suite': suite, 'mode': mode, 'checks': int(match.group(1)), 'status': 'passed'})
        if sources != {name: digest(ROOT / name) for name in sorted(paths)}:
            raise ValueError('sources changed during host qualification')
        report['status'] = 'passed'
    except BaseException as error:
        report['error'] = str(error)
        raise
    finally:
        (out / 'commands.json').write_text(json.dumps(commands, indent=2) + '\n')
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
        files = {p.name: digest(p) for p in sorted(out.iterdir()) if p.is_file() and p.name != 'manifest.json'}
        (out / 'manifest.json').write_text(json.dumps({'version': 1, 'files': files}, indent=2) + '\n')
    print('PASS Mobius session host:', report['cases'])


if __name__ == '__main__':
    main()
