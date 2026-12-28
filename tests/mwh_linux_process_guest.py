#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify native MWH and a dynamically linked Linux fork/execve/wait4 consumer in XOS."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from boot_smoke import Guest
from build_mwh import build
from make_work_disk import create_fat32
from prepare_mwh_thread_inputs import build_probe, verify
from process_smoke import command, resources
from process_wait_any_guest import sha, system_identity, verify_system_identity
from shell_launch_support import bind_system
from task_smoke import pump, send_bytes
from work_disk import transfer

socket_modes = ('stream', 'seqpacket', 'rights', 'pressure', 'bound')
exec_modes = ('exec_child', 'exec_chain', 'exec_errors', 'exec_shared', 'exec_limits', 'exec_busy')
modes = ('true', 'raw', 'glibc', 'pipe', *socket_modes, 'status', 'reap', 'capacity', 'scope',
         'memory', 'fault', 'orphan', *exec_modes, 'long', 'true')


def require(condition, reason):
    if not condition:
        raise AssertionError(reason)


def exec_inputs(probe):
    """Force failure after constructing a complete main image but before committing it."""
    interpreter = b'/lib64/ld-linux-x86-64.so.2\0'
    require(probe.count(interpreter) == 1, 'ambiguous process ELF interpreter')
    return {'bin/bad_image': b'\x7fELF\x02\x01\x01',
            'bin/no_loader': probe.replace(interpreter, b'/lib64/no-linux-x86-64.so.2\0'),
            'bin/bad_loader': probe.replace(interpreter, b'/lib64/xx-linux-x86-64.so.2\0'),
            'lib64/xx-linux-x86-64.so.2': bytes(64)}


def reclaimed(guest, baseline):
    for _ in range(40):
        actual = resources(guest)
        if actual == baseline:
            return actual
        pump(guest, .1)
    raise AssertionError(f'resource leak: {actual} vs {baseline}')


def verify_case(mode, reply, record):
    def numbers(label):
        return [int(n) for n in re.findall(rb'(?m)^MWH_' + label + rb' (\d+)\r?$', reply)]

    for marker in (b'MWH_TARGET_CODE 0\n', b'MWH_TARGET_OUTCOME 1\n', b'kind=exited code=0'):
        require(marker in reply.replace(b'\r\n', b'\n'), f'{mode}: missing {marker!r}: {reply[-1200:]!r}')
    forks, waits = numbers(b'FORK_PID'), numbers(b'WAIT_PID')
    expected = {'true': 0, 'status': 2, 'capacity': 4, 'exec_chain': 2,
                'exec_shared': 0, 'exec_limits': 0, 'exec_busy': 0}.get(mode, 1)
    calls = Counter(numbers(b'SYSCALL'))
    # A wait selector can be -1. Child PIDs and syscall numbers are unsigned.
    parks = list(re.finditer(rb'(?m)^MWH_WAIT_PARK (-?\d+)\r?$', reply))
    selectors = [int(match[1]) for match in parks]
    record.update(forks=forks, reaped=waits, parked=selectors,
                  unsupported=sorted(set(map(int, re.findall(rb'MWH_UNSUPPORTED syscall=(\d+)', reply)))),
                  process_calls={key: calls[key] for key in (56, 57, 59, 61)})
    require(len(set(forks)) == len(forks) == expected and all(pid > 1 for pid in forks),
            f'{mode}: child identity or count: {forks}')
    require(sorted(waits) == ([] if mode == 'orphan' else sorted(forks)), f'{mode}: wait results {waits}')
    for match, selector in zip(parks, selectors):
        require(selector == -1 or selector in forks, f'{mode}: unknown wait selector {selector}')
        # op37 cannot consume the interrupt token. Require the capture and
        # a fresh wait4 syscall before a sibling result or another park.
        resumed = re.search(rb'(?m)^MWH_(SYSCALL 61|WAIT_PID [0-9]+|WAIT_PARK -?[0-9]+)\r?$',
                            reply[match.end():])
        require(resumed and resumed[1] == b'SYSCALL 61', f'{mode}: missing wait4({selector}) re-entry')
        # A later retry after EFAULT cannot stand in for the interrupted call.
        prefix = reply[match.end():match.end() + resumed.start()]
        _, captured, restored = prefix.partition(b'[domain] event=interrupt_capture kind=3 ')
        require(captured and b'MWH_RESULT ' not in restored,
                f'{mode}: wait4({selector}) did not re-enter after capture')
    if mode == 'true':
        return
    marker = ('MWH_PROCESS_' + mode.upper() + '_PASS').encode()
    require(reply.count(marker) == 1, f'{mode}: missing or duplicate result')
    require(not expected or (calls[56 if mode in ('glibc', 'seqpacket', 'long', 'exec_child') else 57]
                             and (mode == 'orphan' or calls[61])),
            f'{mode}: missing process syscalls')
    require(not {56, 57, 59, 61}.intersection(record['unsupported']), f'{mode}: unexpected fallback')
    if mode in exec_modes:
        target = forks[0] if mode in ('exec_child', 'exec_errors') else 1
        pids = [1, 1, forks[1]] if mode == 'exec_chain' else [target]
        errors = {'exec_errors': [-2, -8, -2, -80, -2, -14, -14, -14, -14],
                  'exec_limits': [-7, -7, -7, -7, -95, -13, -36, -36],
                  'exec_busy': [-95]}.get(mode, [])
        attempts = re.split(rb'(?m)^MWH_SYSCALL 59\r?$', reply)[1:]
        results = []
        for attempt in attempts:
            end = re.search(rb'(?m)^MWH_(SYSCALL|RESULT|EXEC_PID) (-?[0-9]+)\r?$', attempt)
            require(end and end[1] != b'SYSCALL', f'{mode}: missing execve result')
            results.append(int(end[2]))
        generations = numbers(b'EXEC_GENERATION')
        resumed = numbers(b'EXEC_RESUMED')
        record['execve'] = {'errors': errors, 'pids': pids, 'generations': generations, 'resumed': resumed}
        require(calls[59] == len(results) and results == errors + pids and numbers(b'EXEC_PID') == pids and
                len(generations) == len(pids) and generations == resumed and min(generations) > 1 and
                b'MWH_EXEC_CLOSE_ERROR' not in reply, f'{mode}: wrong execve transitions {results}, {generations}')
        if mode == 'exec_child':
            require(reply.count(b'MWH_PROCESS_EXEC_NEW_CHILD') == 1, 'child image did not run')
        if mode == 'exec_chain':
            require(generations[1] == generations[0] + 1 and waits == forks,
                    'root image sequence or wait results')
        if mode == 'exec_busy':
            require(calls[56] and numbers(b'CLEAR_TID_ADDRESS'), 'missing live peer and exit cleanup')
    if mode == 'exec_old':
        require(calls[59] == 1 and re.search(rb'(?m)^MWH_SYSCALL 59\r?\nMWH_RESULT -38\r?$', reply)
                and not numbers(b'EXEC_PID'), 'old kernel failed to decline execve')
    if mode in ('raw', 'glibc'):
        require(reply.count(b'MWH_PROCESS_CHILD_IDENTITY') == 1, f'{mode}: child did not run')
    if mode == 'pipe':
        record['pipe_parks'] = numbers(b'PIPE_PARK')
        record['pipe_wakes'] = numbers(b'PIPE_WAKE')
        require(record['pipe_parks'] and Counter(record['pipe_parks']) == Counter(record['pipe_wakes']),
                'pipe waits did not complete')
    if mode in socket_modes:
        required = {'stream': (7, 45, 48, 53, 55), 'seqpacket': (44, 45, 48, 53, 55, 232, 233),
                    'rights': (46, 47, 53), 'pressure': (46, 47, 53), 'bound': (46, 47, 53, 319)}[mode]
        record['socket_calls'] = {key: calls[key] for key in required}
        require(all(calls[key] and key not in record['unsupported'] for key in required),
                f'{mode}: missing socket syscall or fallback')
        # The broker serializes one syscall through its park. Attribute the
        # wait to that call, then match each wake to the same process.
        pending = {}
        events = record['socket_waits'] = []
        syscall = None
        for kind, raw in re.findall(rb'(?m)^MWH_(SYSCALL|SOCKET_PARK|SOCKET_WAKE|POLL_PARKED|POLL_WAKE|'
                                    rb'EPOLL_PARKED|EPOLL_WAKE) (\d+)\r?$', reply):
            number = int(raw)
            if kind == b'SYSCALL':
                syscall = number
                continue
            operation, action = kind.decode().split('_')
            key = operation, number
            if action == 'WAKE':
                require(key in pending, f'{mode}: stray wake {key}')
                events.append([operation, number, pending.pop(key)])
            else:
                require(key not in pending and number in (1, *forks), f'{mode}: unexpected park {key}')
                pending[key] = syscall
        require(not pending, f'{mode}: unfinished socket waits {pending}')
        expected_waits = {'stream': [('POLL', 1, 7), ('SOCKET', forks[0], 45), ('SOCKET', 1, 0), ('SOCKET', 1, 0)],
                          'seqpacket': [('EPOLL', 1, 232)], 'rights': [('SOCKET', 1, 47)],
                          'pressure': [('SOCKET', 1, 46)], 'bound': []}[mode]
        require(not (Counter(expected_waits) - Counter(map(tuple, events))),
                f'{mode}: missing required cross-process waits {events}')
        if mode == 'bound':
            require(calls[57] == 3 and reply.count(b'MWH_RESULT -95\r\n') + reply.count(b'MWH_RESULT -95\n') >= 3,
                    'missing binding-local fork or send refusals')
    if mode == 'capacity':
        require(waits == [forks[1], forks[3], forks[2], forks[0]], 'wrong child reaped after slot reuse')
    if mode == 'orphan':
        require(forks[0] in numbers(b'SUSPEND_PARKED'), 'child did not enter pause before parent exit')
    if mode == 'fault':
        require(re.search(rb'\[task\] event=fault pid=\d+ vector=14 ', reply), 'no native protection fault')
    if mode == 'long':
        require(forks[0] in record['parked'] and calls[61] >= 2, 'no blocked wait4 and re-entry')


def run(guest, report, cases):
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    require(f'[smp] event=runtime online={report["cpus"]}'.encode() in guest.output, 'wrong CPU count')
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'xsh> ')
    baseline = report['baseline'] = resources(guest)
    for mode in cases:
        line = 'exec-driver /bin/mwh ' + ('/bin/true' if mode == 'true' else '/bin/process_probe ' + mode)
        record = {'entry': line, 'status': 'failed'}
        report['checks'].append(record)
        start = time.monotonic()
        timeout = 240 if mode in exec_modes else 150 if mode == 'long' else 90
        reply = command(guest, line, b'kind=', timeout=timeout)
        record['wall_seconds'] = round(time.monotonic() - start, 3)
        verify_case(mode, reply, record)
        record['after'] = reclaimed(guest, baseline)
        record['status'] = 'passed'
        print('PASS', line, flush=True)
    if cases == modes:
        require(any(-1 in case['parked'] for case in report['checks']),
                'no blocking wait4(-1) observed in the process matrix')


def old_identity(system):
    """Check the former kernel against its own independent source and SDK inventory."""
    raw = (system / 'manifest.json').read_bytes()
    manifest = bind_system(system, workspace=system.parent)
    require(manifest == json.loads(raw), 'old kernel changed during binding')
    profile = json.loads((system / 'sdk/manifest.json').read_bytes())['execution_domain']
    require('images' not in profile and profile['processes'] == {
        'query_operation': 35, 'information_version': 9, 'information_bytes': 208, 'operations': [36, 37],
        'bind_process_child': 2, 'clone_batch_pages': 16, 'status_bytes': 48}, 'expected v9 before image replacement')
    return {'build_id': manifest['build_id'], 'source_sha256': manifest['source_sha256'],
            'system_manifest_sha256': sha(system / 'manifest.json'), 'iso_sha256': sha(system / 'xos-install.iso'),
            'sdk_manifest_sha256': sha(system / 'sdk/manifest.json')}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'inputs', 'thread-inputs', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    parser.add_argument('--compat-system', type=Path, help='also run against v9 in an older source tree/build')
    args = parser.parse_args()
    system, runtime, headers = (p.resolve(strict=True) for p in (args.system, args.inputs, args.thread_inputs))
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    report = {'status': 'failed', 'cpus': args.cpus, 'checks': [],
              'scope': 'single-threaded leader, at most three direct children, wait4 without rusage, '
                       'inherited UNIX stream and seqpacket socketpairs, bounded dynamic execve',
              'not_run': ['multithreaded execve replacement', 'nested fork', 'full SIGCHLD and process groups']}
    try:
        identity = report['system'] = system_identity(system)
        previous = args.compat_system.resolve(strict=True) if args.compat_system else None
        if previous:
            report['compatibility'] = {'system': old_identity(previous), 'cpus': args.cpus,
                                       'checks': [], 'status': 'failed'}
        native = build(system, out / 'native')
        native_receipt = out / 'native/build_receipt.json'
        probe = build_probe(headers, runtime, out / 'linux', 'process_probe')
        executable = out / 'linux/process_probe.elf'
        report['qemu'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        report['native_sha256'] = json.loads(native_receipt.read_bytes())['elf_sha256']
        report['probe_sha256'] = probe['elf_sha256']
        fixed = {native: report['native_sha256'], executable: report['probe_sha256'],
                 native_receipt: sha(native_receipt), out / 'linux/receipt.json': sha(out / 'linux/receipt.json'),
                 headers / 'receipt.json': probe['input_receipt_sha256'], Path(__file__): sha(Path(__file__))}
        report['receipts'] = {'native': fixed[native_receipt], 'probe': fixed[out / 'linux/receipt.json'],
                              'runner': fixed[Path(__file__)]}
        sources = report['sources'] = json.loads(native_receipt.read_bytes())['sources']
        for name, digest in probe['dependency_sha256'].items():
            if name.startswith('$SOURCE/'):
                sources[name.removeprefix('$SOURCE/')] = digest
        sources['scripts/prepare_mwh_thread_inputs.py'] = probe['builder_sha256']
        files = {'/bin/mwh': native, '/mwh/rootfs/bin/process_probe': executable}
        report['exec_inputs'] = {}
        for name, data in exec_inputs(executable.read_bytes()).items():
            path = out / 'linux' / Path(name).name
            path.write_bytes(data)
            fixed[path] = report['exec_inputs'][name] = sha(path)
            files['/mwh/rootfs/' + name] = path
        lock = root / 'tests/fixtures/mwh/dynamic_inputs.json'
        fixed[lock] = sha(lock)
        locked = json.loads(lock.read_text())['files']
        for name in ('bin/true', 'lib64/ld-linux-x86-64.so.2', 'lib/x86_64-linux-gnu/libc.so.6'):
            path = runtime / 'rootfs' / name
            fixed[path] = locked[name]['sha256']
            files['/mwh/rootfs/' + name] = path
        report['runtime'] = {name: fixed[path] for name, path in files.items() if path.is_relative_to(runtime)}

        def check_inputs():
            require(all(sha(path) == value for path, value in fixed.items()), 'changed acceptance inputs')
            require(all(sha(root / name) == value for name, value in sources.items()), 'changed source')
            verify(headers)
            verify_system_identity(system, identity)
            if previous:
                require(old_identity(previous) == report['compatibility']['system'], 'v9 inputs changed')

        check_inputs()
        with TemporaryDirectory(prefix='mwh_process_') as temp:
            disk = Path(temp) / 'work.img'
            create_fat32(disk, 512)
            for folder in ('/bin', '/mwh', '/mwh/rootfs', '/mwh/rootfs/bin', '/mwh/rootfs/lib',
                           '/mwh/rootfs/lib/x86_64-linux-gnu', '/mwh/rootfs/lib64'):
                transfer(disk, 'mkdir', folder)
            for destination, path in files.items():
                transfer(disk, 'import', destination, path)
            report['disk_sha256'] = sha(disk)
            guest = Guest(system / 'xos-install.iso', 'process', work_disk=disk, log_dir=out, cpus=args.cpus)
            try:
                run(guest, report, modes)
            finally:
                guest.close()
                report['serial_sha256'] = sha(out / 'process_serial.log')
            if previous:
                compat = report['compatibility']
                compat['disk_sha256'] = sha(disk)
                guest = Guest(previous / 'xos-install.iso', 'compat', work_disk=disk, log_dir=out, cpus=args.cpus)
                try:
                    run(guest, compat, ('true', 'glibc', 'exec_old', 'true'))
                finally:
                    guest.close()
                    compat['serial_sha256'] = sha(out / 'compat_serial.log')
                compat['status'] = 'passed_subset'
        check_inputs()
        report['status'] = 'passed_subset'
    except BaseException as error:
        report['failure'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS MWH Linux processes', args.cpus, 'vCPU')


if __name__ == '__main__':
    main()
