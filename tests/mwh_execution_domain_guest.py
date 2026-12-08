#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Qualify execution-domain contexts against a bound system/SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from boot_smoke import Guest
from glibc_g1_probe import clean_build_environment
from make_work_disk import create_fat32
from process_smoke import command, resources
from process_wait_any_guest import system_identity, verify_system_identity
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS
from work_disk import transfer


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 2, 4), default=1)
    parser.add_argument('--integration', action='store_true',
                        help='bounded SMP/mainline checks without the 100-cycle or capacity matrix')
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    out = args.output.absolute()
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cases': [], 'cpus': args.cpus,
              'scope': 'controlled_contexts_mainline_integration' if args.integration
                       else 'controlled_contexts_static_linux_abi',
              'not_run': ['dynamic_loader', 'wechat', 'signals', 'linux_clone_futex', 'exec',
                          'shared_cow_pager', 'same_process_parallel_smp', '128_live_contexts',
                          'physical_allocation_failure_injection']}
    if args.cpus == 1:
        report['not_run'].append('smp')
    if args.integration:
        report['not_run'] += ['100_cycle_stress', 'binding_capacity', 'copy_quota']
    guest = None
    try:
        identity = system_identity(system)
        report.update(identity)
        report['source_commit'] = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip()
        env, removed = clean_build_environment(os.environ)
        env['LC_ALL'] = 'C'
        report['sanitized_environment'] = removed
        sdk = system / 'sdk'
        compiler = 'x86_64-elf-g++'
        report['tools'] = {name: subprocess.check_output([name, '--version'], text=True, env=env).splitlines()[0]
                           for name in (compiler, 'x86_64-elf-as', 'x86_64-elf-ld', 'qemu-system-x86_64')}
        headers = subprocess.check_output([compiler, '-print-file-name=include'], text=True, env=env).strip()
        libgcc = Path(subprocess.check_output([compiler, '-print-libgcc-file-name'], text=True, env=env).strip())
        archives = [sdk / ('lib/' + name) for name in ('libxos.a', 'libxos_loader.a', 'libc.a', 'libm.a')]
        report['link_inputs'] = {path.name: sha(path) for path in [*archives, libgcc, sdk / 'crt0.o', sdk / 'user.ld']}
        names = ['write_exit', 'unknown_call', 'copy_roundtrip', 'native_bypass', 'bad_stack', 'pages_tls', 'contexts', 'word_wait']
        sources = [Path(__file__), root / 'tests/fixtures/mwh/domain_probe.cpp', root / 'tests/fixtures/mwh/linux_probe.ld']
        sources += [root / f'tests/fixtures/mwh/{name}.S' for name in names]
        report['sources'] = {str(path.relative_to(root)): sha(path) for path in sources}
        obj = out / 'domain_probe.o'
        binary = out / 'domain_probe.elf'
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, '-fno-builtin', '-nostdinc',
                        '-isystem', str(sdk / 'include'), '-isystem', headers, '-c', str(sources[1]),
                        '-o', str(obj)], check=True, env=env)
        subprocess.run([compiler, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                        '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), str(obj), '-Wl,--start-group',
                        *map(str, archives), str(libgcc), '-Wl,--end-group', '-o', str(binary)], check=True, env=env)
        for name in names:
            subprocess.run(['x86_64-elf-as', '--64', str(root / f'tests/fixtures/mwh/{name}.S'),
                            '-o', str(out / (name + '.o'))], check=True, env=env)
            subprocess.run(['x86_64-elf-ld', '-T', str(sources[2]), str(out / (name + '.o')),
                            '-o', str(out / (name + '.elf'))], check=True, env=env)
        report['elfs'] = {name + '.elf': sha(out / (name + '.elf')) for name in ['domain_probe', *names]}
        with tempfile.TemporaryDirectory(prefix='mwh_domain_disk_') as directory:
            disk = Path(directory) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            for name in ['domain_probe', *names]:
                transfer(disk, 'import', '/bin/' + name, out / (name + '.elf'))
            guest = Guest(system / 'xos-install.iso', 'runtime', work_disk=disk, log_dir=out, cpus=args.cpus)
            guest.expect(b'xos64> ', timeout=45)
            command(guest, 'run', b'xsh> ')
            assert f'[smp] event=runtime online={args.cpus}'.encode() in guest.output
            for pid in range(1, 7):
                command(guest, 'kill ' + str(pid), b'xsh> ')
            command(guest, 'trace on', b'xsh> ')
            baseline = resources(guest)
            report['baseline_free_pages_tasks_completions'] = baseline
            cases = ['', '/bin/copy_roundtrip normal', '/bin/write_exit quota',
                     '/bin/native_bypass killed', '/bin/bad_stack killed', '/bin/pages_tls pages_tls', '/bin/write_exit timeout',
                     '/bin/write_exit broker_exit', '/bin/write_exit broker_exit_building',
                     'capacity', '/bin/write_exit controller_exit', 'stress', 'contexts_stress', '/bin/contexts contexts',
                     '/bin/contexts contexts_main_first', '/bin/contexts contexts_auto_abort',
                     '/bin/contexts contexts_broker_exit', '/bin/contexts contexts_controller_exit', '/bin/contexts contexts_timeout',
                     '/bin/contexts contexts_revoke', '/bin/contexts contexts_group_exit', '/bin/contexts contexts_final_status',
                     '/bin/word_wait word_normal', '/bin/word_wait word_timeout', '/bin/word_wait word_unmap',
                     '/bin/word_wait word_protect', '/bin/word_wait word_broker_exit', '/bin/word_wait word_controller_exit',
                     '/bin/word_wait word_long', '/bin/word_wait word_multi', 'word_stress']
            if args.integration:
                cases = ['', '/bin/copy_roundtrip normal', '/bin/native_bypass killed',
                         '/bin/bad_stack killed', '/bin/pages_tls pages_tls', '/bin/write_exit timeout',
                         '/bin/write_exit broker_exit', '/bin/write_exit controller_exit', '/bin/contexts contexts',
                         '/bin/contexts contexts_main_first', '/bin/contexts contexts_auto_abort',
                         '/bin/contexts contexts_broker_exit', '/bin/contexts contexts_controller_exit',
                         '/bin/contexts contexts_timeout', '/bin/contexts contexts_revoke',
                         '/bin/contexts contexts_group_exit', '/bin/contexts contexts_final_status',
                         '/bin/word_wait word_normal', '/bin/word_wait word_timeout', '/bin/word_wait word_unmap',
                         '/bin/word_wait word_protect', '/bin/word_wait word_broker_exit', '/bin/word_wait word_controller_exit',
                         '/bin/word_wait word_multi']
            for arguments in cases:
                line = 'exec-driver /bin/domain_probe ' + arguments
                reply = command(guest, line, b'xsh> ', timeout=180 if arguments in ('stress','contexts_stress','word_stress') else
                                70 if arguments == '/bin/word_wait word_long' else 45)
                # Other CPUs may emit a complete reclaim record inside the wait line.
                # Strip only that structured diagnostic; still require the actual exit status.
                status_reply = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', reply)
                assert b'F11_DOMAIN_PASS' in reply and b'kind=exited code=0' in status_reply and b'F11_FAIL' not in reply, reply
                after = resources(guest)
                for _ in range(20):
                    if after == baseline:
                        break
                    pump(guest, 0.1)
                    after = resources(guest)
                assert after == baseline, (baseline, after)
                report['cases'].append({'command': line, 'status': 'passed', 'after': after})
                print('PASS', arguments or 'write_exit + unknown_call', flush=True)
            reply = command(guest, 'exec-file /bin/write_exit', b'xsh> ', timeout=45)
            assert b'kind=killed' in reply and b'MWH_WRITE_RETURN_OK' not in reply, reply
            assert resources(guest) == baseline
            report['cases'].append({'command': 'exec-file /bin/write_exit', 'status': 'passed_unbound_syscall_refused'})
            report['activity_wait_cpus'] = sorted({int(cpu) for cpu in re.findall(
                rb'\[domain\] event=activity_wait cpu=(\d+) generation=\d+', guest.output)})
            assert report['activity_wait_cpus'], 'no observed execution-domain broker blocking wait'
            if args.integration and args.cpus > 1:
                report['syscall_cpus'] = sorted({int(cpu) for cpu in re.findall(
                    rb'\[domain\] event=trap cpu=(\d+) generation=\d+', guest.output)})
                report['remote_resumes'] = [list(map(int, item)) for item in re.findall(
                    rb'\[domain\] event=remote_resume cpu=(\d+) owner=(\d+) generation=(\d+)', guest.output)]
                assert len(report['syscall_cpus']) >= 2 and any(report['syscall_cpus']), report['syscall_cpus']
                assert report['remote_resumes'], 'no observed owner-CPU execution-domain resume'
            verify_system_identity(system, identity)
            assert all(sha(root / path) == digest for path, digest in report['sources'].items())
            report['status'] = 'passed_subset'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        if guest:
            (out / 'serial.txt').write_bytes(guest.output)
            guest.close()
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
