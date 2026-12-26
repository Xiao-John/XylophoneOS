#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the patch's receive/abort code with IPC and parse-only WebCore substitutes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    patch = ROOT / 'src/ports/webkit/page/shared_memory_transfer_xos.patch'
    fixture = ROOT / 'tests/fixtures/webkit/receive_recovery_host.cpp'
    inputs = [patch, fixture, Path(__file__).resolve(),
              *sorted((ROOT / 'src/shared/include/xos').glob('*.hpp')),
              *sorted((ROOT / 'src/user/include/xos').glob('*.hpp'))]
    snapshot = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
    additions, active = {}, None
    for line in patch.read_text().splitlines():
        if line.startswith('+++ b/'):
            active = line[6:]
            additions[active] = []
        elif active and line.startswith('+'):
            additions[active].append(line[1:])
    header = '\n'.join(additions['Source/WebCore/platform/xos/SharedMemoryTransferXOS.h']) + '\n'
    cpp = '\n'.join(additions['Source/WebCore/platform/xos/SharedMemoryXOS.cpp']) + '\n'
    helpers = cpp[cpp.index('namespace {\n\nconstexpr uint32_t transfer_magic'):cpp.index('xos_memory_offer::xos_memory_offer')]
    receive = cpp[cpp.index('xos_memory_loan::xos_memory_loan'):cpp.index('xos_loan_result xos_memory_loan::release')]
    (args.output / 'SharedMemory.h').write_text('// WebCore substitute types are supplied by the host fixture.\n')
    (args.output / 'SharedMemoryTransferXOS.h').write_text(header)
    (args.output / 'receipt_under_test.hpp').write_text(
        '#include "SharedMemoryTransferXOS.h"\nnamespace WebCore {\n'
        'namespace { constexpr uint64_t grant_limit = 64 * 4096; }\n' + helpers + receive + '}\n')
    flags = ['-std=c++17', '-O1', '-g', '-Wall', '-Wextra', '-Werror']
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
    command = [os.environ.get('CXX', 'c++'), *flags, '-I', str(args.output),
               '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include'),
               str(fixture), '-o', str(args.output / 'fixture')]
    built = subprocess.run(command, capture_output=True, text=True)
    (args.output / 'build.log').write_text(built.stdout + built.stderr)
    result = None
    if not built.returncode:
        environment = dict(os.environ)
        if args.sanitize:
            environment['ASAN_OPTIONS'] = 'detect_leaks=0:abort_on_error=1'
        result = subprocess.run([str(args.output / 'fixture')], env=environment, capture_output=True, text=True)
        (args.output / 'run.log').write_text(result.stdout + result.stderr)
    stable = snapshot == {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
    report = {'status': 'passed' if not built.returncode and result.returncode == 0 and stable else 'failed',
              'scope': 'actual patch receive/abort and SDK receipt helper; IPC/clock mocked; WebCore mapping not executed',
              'sanitized': args.sanitize, 'lsan': 'not_run', 'guest': 'not_run', 'upstream_webkit_build': 'not_run',
              'source_stable': stable, 'source_inputs': snapshot, 'compile_argv': command,
              'compile_exit': built.returncode, 'run_exit': result.returncode if result else None}
    (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    if report['status'] != 'passed':
        print(built.stderr if built.returncode else result.stdout + result.stderr)
        raise SystemExit(1)
    print(result.stdout, end='')


if __name__ == '__main__':
    main()
