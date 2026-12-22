# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise actual delegation recipient ordering with a delayed control peer.

The probe and SDK helpers run unchanged. IPC scheduling, peer replies and sys88
objects are injected; this proves fixture shutdown ordering, not kernel policy.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import resource
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def no_core():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--negative-control', action='store_true',
                        help='remove only the recipient terminal ACK wait in a private copy')
    args = parser.parse_args()
    output = args.output.absolute()
    output.mkdir(parents=True, exist_ok=False)
    probe = ROOT / 'tests/fixtures/ipc_v1/delegation_probe.cpp'
    fixture = ROOT / 'tests/fixtures/ipc_v1/delegation_protocol_host.cpp'
    common = ROOT / 'tests/fixtures/ipc_common.hpp'
    inputs = [probe, fixture, common, Path(__file__).resolve(),
              *sorted((ROOT / 'src/shared/include/xos').glob('*.hpp')),
              *sorted((ROOT / 'src/user/include/xos').glob('*.hpp'))]
    snapshot = {str(path.relative_to(ROOT)): sha(path) for path in inputs}
    selected = probe
    if args.negative_control:
        source = probe.read_text()
        wait = '    receive(control, 50, nonce);\n'
        if source.count(wait) != 1:
            raise ValueError('terminal ACK wait no longer occurs exactly once')
        private = output / 'fixtures/ipc_v1'
        private.mkdir(parents=True)
        selected = private / probe.name
        selected.write_text(source.replace(wait, '', 1))
        (private.parent / common.name).write_bytes(common.read_bytes())
    flags = ['-std=c++17', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
    if args.sanitize:
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-pie', '-no-pie']
    command = [os.environ.get('CXX', 'c++'), *flags,
               '-DXOS_DELEGATION_PROBE_SOURCE="' + str(selected) + '"',
               '-I', str(ROOT / 'src/shared/include'), '-idirafter', str(ROOT / 'src/user/include'),
               str(fixture), '-o', str(output / 'fixture')]
    compiled = subprocess.run(command, capture_output=True, text=True)
    (output / 'build.log').write_text(compiled.stdout + compiled.stderr)
    result = None
    if compiled.returncode == 0:
        environment = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:abort_on_error=1')
        result = subprocess.run([str(output / 'fixture')], capture_output=True, text=True,
                                env=environment, preexec_fn=no_core)
        (output / 'run.log').write_text(result.stdout + result.stderr)
    expected = result is not None and ((result.returncode == -6 and
        'terminal_result_consumed_before_close' in result.stderr) if args.negative_control else result.returncode == 0)
    stable = snapshot == {str(path.relative_to(ROOT)): sha(path) for path in inputs}
    status = ('negative_control_rejected' if args.negative_control else 'passed') if expected and stable else 'failed'
    report = {'status': status, 'source_stable': stable, 'inputs': snapshot,
              'scope': 'actual recipient and SDK; delayed peer, queue invalidation and sys88 boundary injected',
              'sanitized': args.sanitize, 'lsan': 'not_run', 'guest': 'not_run',
              'negative_control': args.negative_control, 'compile_argv': command,
              'compile_exit': compiled.returncode, 'run_exit': result.returncode if result else None,
              'selected_probe_sha256': sha(selected)}
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(status)
    if status == 'failed':
        print(compiled.stderr if compiled.returncode else result.stdout + result.stderr)
        raise SystemExit(1)


if __name__ == '__main__':
    main()
