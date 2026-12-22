#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify explicit 128-thread GNU pthreads and unchanged legacy thread programs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from build_glibc_sdk import inputs as sdk_inputs
from foundation_memory_guest import command_recipe, require, verify_system
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes
from work_disk import transfer


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system-build', type=Path, required=True)
    parser.add_argument('--glibc-build', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--repetitions', type=int, default=2, choices=range(1, 6))
    args = parser.parse_args()
    system, sdk, output = args.system_build.resolve(), args.glibc_build.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {'suite': 'f06_extended_pthreads', 'status': 'failed', 'runs': [], 'programs': {},
              'not_run': ['shared_online_128_thread_guest', 'SMP', 'long_term_stress', 'physical_hardware'],
              'pthread_cancel': 'explicit_ENOTSUP; sleep interruption and native process cancellation are separate operations'}
    bindings = {}; guest = None
    try:
        system_binding = verify_system(system)
        sdk_path = sdk / 'manifest.json'
        manifest = json.loads(sdk_path.read_text())
        require(manifest.get('status') == 'static_sdk_built' and manifest['inputs'] == sdk_inputs(),
                'GNU SDK source snapshot differs')
        sdk_sha = sha(sdk_path)
        capacities = manifest['resource_capacity']
        require(capacities['thread_profile']['legacy_limit'] == 4 and
                capacities['thread_profile']['maximum'] == 32 and
                capacities['extended_thread_profile']['maximum'] == 128 and
                capacities['extended_thread_profile']['configure_mode'] == 2,
                'SDK did not select the explicit high-arena extension')

        def verify_sdk():
            require(sha(sdk_path) == sdk_sha and sdk_inputs() == manifest['inputs'], 'GNU SDK changed')
            for name, digest in manifest['artifacts'].items():
                require(sha(sdk / 'sysroot' / name) == digest, 'GNU SDK artifact changed: ' + name)

        verify_sdk()
        bindings.update(system=system_binding, sdk_manifest_sha256=sdk_sha)
        report.update(resource_capacity=capacities, source_binding_before='passed',
                      git_commit=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip())
        cases = [
            ('extended_threads', 'extended_threads.c', [
                'F06_PTHREAD_PASS round=0 threads=128 overflow_atomic tls_tsd_names_guard stale_tid exact_reclaim',
                'F06_PTHREAD_PASS round=1 threads=128 overflow_atomic tls_tsd_names_guard stale_tid exact_reclaim',
                'F06_PTHREAD_PASS round=2 threads=128 overflow_atomic tls_tsd_names_guard stale_tid exact_reclaim',
                'F06_PTHREAD_PASS join detach interruptible_sleep pthread_cancel_explicit_enotsup complete']),
            ('legacy_threads', 'threads.c', ['G3-T PASS complete']),
            ('legacy_detached', 'detached_threads.c', ['G3-T PASS detached creation detach TSD slots kernel-stack recovery rounds=16']),
        ]
        for name, fixture, _ in cases:
            source = ROOT / 'tests/fixtures/glibc_g3' / fixture
            binary = output / (name + '.elf')
            invocation = [sys.executable, str(ROOT / 'scripts/build_glibc_program.py'),
                          '--sdk', str(sdk / 'sysroot'), '--source', str(source), '--output', str(binary)]
            with (output / (name + '_build.log')).open('w') as log:
                subprocess.run(invocation, cwd=ROOT, check=True, stdout=log, stderr=subprocess.STDOUT)
            report['programs'][name] = {'source': str(source.relative_to(ROOT)), 'source_sha256': sha(source),
                                        'elf_sha256': sha(binary), 'build_command': invocation}
        with tempfile.TemporaryDirectory(prefix='xos_f06_threads_') as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            for name, _, _ in cases:
                transfer(disk, 'import', '/bin/' + name, output / (name + '.elf'))
            guest = Guest(system / 'xos-install.iso', 'f06_threads', work_disk=disk,
                          iso=True, qmp_enabled=False, log_dir=output)
            report['qemu_command_recipe'] = command_recipe(guest.command, system, disk, guest)
            bindings['qemu_executable_sha256'] = sha(guest.command[0])
            (output / 'qemu_version.txt').write_text(subprocess.check_output(
                [guest.command[0], '--version'], text=True, timeout=10))
            guest.expect(b'xos64> ', timeout=90); send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=90)
            command(guest, 'demo quiet', b'demo tasks')
            baseline = resources(guest)
            report['baseline'] = baseline
            for name, _, markers in cases:
                for repetition in range(args.repetitions if name == 'extended_threads' else 1):
                    captured = command(guest, 'exec-driver /bin/' + name, b'kind=exited code=', timeout=180)
                    (output / f'{name}_{repetition + 1}.log').write_bytes(captured)
                    require(re.findall(rb'\[wait\] pid=\d+ kind=exited code=(-?\d+)', captured) == [b'0'],
                            name + ' did not exit successfully')
                    for marker in markers:
                        require(captured.count(marker.encode()) == 1, 'Missing/repeated guest evidence: ' + marker)
                    for marker in (b'_FAIL', b'event=fault', b'[panic]', b'event=exit_cleanup_timeout'):
                        require(marker not in captured, 'Guest fault: ' + marker.decode())
                    after = resources(guest)
                    require(after == baseline, f'Global resource drift: {baseline} -> {after}')
                    report['runs'].append({'program': name, 'repetition': repetition + 1,
                                           'status': 'passed', 'markers': markers, 'resources': after})
                    print('PASS', name, repetition + 1, flush=True)
            guest.close(); guest = None
        require(verify_system(system) == system_binding, 'System source/artifact changed during qualification')
        verify_sdk()
        for name, record in report['programs'].items():
            require(sha(ROOT / record['source']) == record['source_sha256'] and
                    sha(output / (name + '.elf')) == record['elf_sha256'], 'Guest source/artifact changed')
        report['source_binding_after'] = 'passed'; report['status'] = 'passed'
        return 0
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error); print('FAIL:', error, file=sys.stderr); return 1
    finally:
        if guest is not None: guest.close()
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
        bindings['runner_sha256'] = sha(__file__)
        files = {path.relative_to(output).as_posix(): sha(path) for path in sorted(output.rglob('*'))
                 if path.is_file() and path.name != 'manifest.json'}
        (output / 'manifest.json').write_text(json.dumps({'version': 1, 'files': files,
            'external_bindings': bindings}, indent=2) + '\n')


if __name__ == '__main__':
    raise SystemExit(main())
