#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify global pipe saturation and reclamation using ordinary guest processes."""
import argparse
import re
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from boot_smoke import Guest
from f22_file_pager_guest import assert_reclaimed, create_gate, receipt_from, require, sample, wait_for
from make_work_disk import create_fat32
from process_smoke import command
from shell_launch_support import bind_system, boot_guest, sha, write_report
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer

ROOT = Path(__file__).resolve().parents[1]
PROBE = '/bin/f23_pipe.elf'
TRANSFER = '/bin/pipe_transfer.elf'
WAITER = '/bin/pipe_wait_reuse.elf'
SOURCES = ('tests/fixtures/f23_pipe_objects_guest.cpp', 'tests/fixtures/pipe_transfer_probe.cpp', 'tests/fixtures/f23_pipe_wait_reuse_guest.cpp',
           'src/user/arch/x86_64/thread_core.cpp', 'src/user/include/xos/thread_core.hpp', 'tests/fixtures/vm2/file_pager_fixture.hpp',
           'tests/f23_pipe_objects_guest.py', 'tests/f22_file_pager_guest.py',
           'tests/f20_ipc_resource_guest.py', 'tests/f20_files_resource_observation_guest.py',
           'tests/shell_launch_support.py', 'tests/boot_smoke.py', 'tests/process_smoke.py',
           'tests/task_smoke.py', 'tests/kernel_smoke.py', 'scripts/toolchain.py',
           'scripts/make_work_disk.py', 'scripts/work_disk.py', 'scripts/run_qemu.py', 'scripts/seed_preflight.py')


def build_probe(system, output):
    sdk, compiler = system / 'sdk', tool('g++')
    obj, elf = output / 'fixture.o', output / 'fixture.elf'
    with (output / 'compile.log').open('w') as log:
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, '-I', sdk / 'include', '-c',
                        ROOT / SOURCES[0], '-o', obj], check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run([compiler, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                        '-T', sdk / 'user.ld', sdk / 'crt0.o', obj, sdk / 'lib/libxos.a', '-o', elf],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    transfer = output / 'pipe_transfer.elf'
    with (output / 'transfer_compile.log').open('w') as log:
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, '-I', sdk / 'include', '-c',
                        ROOT / 'tests/fixtures/pipe_transfer_probe.cpp', '-o', obj],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run([compiler, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                        '-T', sdk / 'user.ld', sdk / 'crt0.o', obj, '-Wl,--start-group',
                        sdk / 'lib/libxos.a', sdk / 'lib/libxos_loader.a', '-Wl,--end-group', '-o', transfer],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    waiter = output / 'pipe_wait_reuse.elf'
    thread_obj = output / 'thread_core.o'
    with (output / 'waiter_compile.log').open('w') as log:
        for source, target in (('tests/fixtures/f23_pipe_wait_reuse_guest.cpp', obj),
                               ('src/user/arch/x86_64/thread_core.cpp', thread_obj)):
            subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, '-I', sdk / 'include',
                            '-I', ROOT / 'src/user/include', '-c', ROOT / source, '-o', target], check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run([compiler, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                        '-T', sdk / 'user.ld', sdk / 'crt0.o', obj, thread_obj, sdk / 'lib/libxos.a', '-o', waiter],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink(); thread_obj.unlink()
    return elf, transfer, waiter, sha(compiler)


def run_sync(guest, arguments, marker, value):
    start = len(guest.output)
    output = command(guest, 'exec-driver ' + PROBE + ' ' + ' '.join(arguments),
                     b'kind=exited code=', timeout=60)
    pid, observed = receipt_from(guest, marker, start)
    waited = re.findall(rb'\[wait\] pid=(\d+) kind=exited code=0', output)
    require(observed == value and len(waited) == 1 and int(waited[0]) == pid,
            'synchronous probe receipt or exit mismatch')
    return pid


def run(guest, report):
    boot_guest(guest)
    command(guest, 'audio stop', b'xsh> ')
    baseline = sample(guest)
    report['baseline'] = baseline
    output = command(guest, 'exec-driver ' + WAITER, b'kind=exited code=', timeout=60)
    require(b'F23_PIPE_WAIT_REUSE_PASS' in output and b'F23_PIPE_WAIT_FAIL' not in output and
            re.search(rb'kind=exited code=0', output), 'blocked waiter reuse regression failed')
    assert_reclaimed(guest, baseline)
    report['waiter_reuse'] = {'old_token_after_replacement': 'passed',
                              'slot_reuse': 'inferred from first-free policy without competing creators; not directly observed'}
    start = len(guest.output)
    output = command(guest, 'exec-driver ' + PROBE + ' owner -', b'kind=exited code=', timeout=60)
    owner_pid, alias_pid = receipt_from(guest, 'F23_PIPE_OWNER_CHILD', start)
    waited = re.findall(rb'\[wait\] pid=(\d+) kind=exited code=0', output)
    require(len(waited) == 1 and int(waited[0]) == owner_pid and alias_pid != owner_pid,
            'fork owner identity or exit mismatch')
    start = len(guest.output)
    create_gate(guest, '/powner')
    require(receipt_from(guest, 'F23_PIPE_OWNER_DONE', start) == (alias_pid, 0), 'orphan alias lost original budget')
    assert_reclaimed(guest, baseline)
    report['creator_exit'] = {'creator': owner_pid, 'alias': alias_pid}
    report['transfer_cases'] = []
    for mode in ('invalid', 'readonly', 'pending', 'capacity', 'stdio_replacement', 'loader', 'positive'):
        output = command(guest, 'exec-driver ' + TRANSFER + ' ' + mode, b'kind=exited code=', timeout=60)
        require(('PIPE_TRANSFER_PASS ' + mode).encode() in output and b'PIPE_TRANSFER_FAIL' not in output and
                re.search(rb'kind=exited code=0', output), 'native transfer regression failed: ' + mode)
        assert_reclaimed(guest, baseline)
        report['transfer_cases'].append(mode)
    holders = []
    for index in range(8):
        start = len(guest.output)
        command(guest, 'spawn-file ' + PROBE + ' hold ' + ('/pzero' if index == 0 else '/pall'),
                b'xsh> ', timeout=30)
        pid, count = receipt_from(guest, 'F23_PIPE_READY', start)
        require(pid and count == 8, 'holder failed to fill its quota')
        holders.append(pid)
    require(len(set(holders)) == 8, 'holders must be distinct processes')
    denied = run_sync(guest, ('probe', 'deny'), 'F23_PIPE_PROBE', 0)
    create_gate(guest, '/pzero')
    wait_for(guest, holders[0], 'exited')
    admitted = run_sync(guest, ('probe', 'allow'), 'F23_PIPE_PROBE', 1)
    quota = run_sync(guest, ('quota', '-'), 'F23_PIPE_BUDGET', 1)
    create_gate(guest, '/pall')
    for pid in holders[1:]:
        wait_for(guest, pid, 'exited')
    require(b'F22_PAGER_FAIL' not in guest.output, 'guest fixture reported a failure')
    report['holders'] = holders
    report['admission'] = {'simultaneous_pipe_objects': 64, 'denied_pid': denied, 'retry_pid': admitted, 'tree_budget_pid': quota}
    report['reclaimed'] = assert_reclaimed(guest, baseline)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--system-source', type=Path, default=ROOT)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    require(not output.is_relative_to(system) and not system.is_relative_to(output), 'overlapping output')
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'scope': 'ordinary native pipe objects across eight processes',
              'inputs': {'sources': {name: sha(ROOT / name) for name in SOURCES}}}
    try:
        manifest = bind_system(system, args.system_source.resolve())
        elf, transfer_elf, waiter_elf, compiler = build_probe(system, output)
        report['inputs'].update(build_id=manifest['build_id'], system_manifest=sha(system / 'manifest.json'),
                                sdk_manifest=sha(system / 'sdk/manifest.json'),
                                iso=manifest['artifacts']['xos-install.iso']['sha256'],
                                fixture_elf=sha(elf), transfer_elf=sha(transfer_elf),
                                waiter_elf=sha(waiter_elf), compiler=compiler)
        with TemporaryDirectory(prefix='f23_pipe_', dir=output) as tmp:
            disk = Path(tmp) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', PROBE, elf)
            transfer(disk, 'import', TRANSFER, transfer_elf)
            transfer(disk, 'import', WAITER, waiter_elf)
            guest = Guest(system / 'xos-install.iso', 'f23_pipe_objects', work_disk=disk, iso=True,
                          qmp_enabled=False, log_dir=output)
            try:
                qemu = guest.command[0]
                report['inputs']['qemu_sha256'] = sha(qemu)
                report['qemu_version'] = subprocess.check_output([qemu, '--version'], text=True, timeout=10).splitlines()[0]
                run(guest, report)
                require(sha(qemu) == report['inputs']['qemu_sha256'], 'QEMU changed')
            finally:
                guest.close()
                (output / 'guest.serial.log').write_bytes(guest.output)
        require(bind_system(system, args.system_source.resolve()) == manifest and
                all(sha(ROOT / name) == value for name, value in report['inputs']['sources'].items()) and
                sha(elf) == report['inputs']['fixture_elf'] and
                sha(transfer_elf) == report['inputs']['transfer_elf'] and
                sha(waiter_elf) == report['inputs']['waiter_elf'], 'bound inputs changed')
        report['status'] = 'passed'
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error)
        raise
    finally:
        write_report(output / 'report.json', report)
    print('PASS F23 global pipe capacity, independent progress and reclamation')


if __name__ == '__main__':
    main()
