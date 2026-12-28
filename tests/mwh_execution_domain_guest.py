#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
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


def live_vm_steps(case):
    # Action, old and requested permissions, last word observed by the parent.
    steps = []
    if case.endswith('_fault'):
        for cycle in range(1, 4):
            steps.extend([(7, 0, 1, 0), (8, 1, 3, 0x13579bdf + cycle), (9, 3, 0, 0x2468ace0 + cycle)])
    steps.extend([(7, 0, 1, 0), (8, 1, 3, 0x13579bdf), (8, 3, 1, 0x2468ace0)])
    if case.endswith('read_fault'):
        return steps
    steps.append((8, 1, 0, 0x2468ace0))
    if case.endswith('none_fault'):
        return steps
    steps.extend([(8, 0, 5, 0x2468ace0), (8, 5, 3, 0x2468ace0), (9, 3, 0, 0xa55a1234)])
    if case.endswith('unmap_fault'):
        return steps
    steps.extend([(7, 0, 1, 0), (8, 1, 3, 0x76543210), (9, 3, 0, 0xfedcba98)])
    for cycle in range(16):
        steps.extend([(7, 0, 3, 0), (9, 3, 0, 0x31415926 + cycle)])
    return steps


def live_vm_trace(reply, case):
    # Preserve the first refusal and kernel diagnostics even if recovery fails.
    events, updates, failures, diagnostics = [], [], [], []
    for line in reply.splitlines():
        if b'F11_LIVE_VM_' in line:
            events.append(line)
            if line.startswith(b'F11_LIVE_VM_REJECT '):
                failures.append(list(map(int, line.split()[1:])))
        elif line.startswith(b'[smp] event=tlb_wait_failed '):
            diagnostics.append(line.decode())
        elif b'[domain] event=page_update' in line:
            match = re.fullmatch(rb'\[domain\] event=page_update cpu=(\d+) owner=(\d+) action=(\d+) '
                                 rb'address=(\d+) result=(-?\d+)', line)
            assert match, line
            cpu, owner, action, address, result = map(int, match.groups())
            updates.append([cpu, owner, action, address, result])
            events.append((action, result))
    return {'case': case, 'status': 'failed', 'updates': updates, 'first_attempt_failures': failures,
            'tlb_wait_failed': diagnostics}, events


def verify_live_vm(reply, record, events, cpus):
    plan = live_vm_steps(record['case'])
    for cpu, owner, _, address, _ in record['updates']:
        assert cpu != owner and max(cpu, owner) < cpus and address == 0x52000000, record['updates']
    # Only a live remote owner produces a kernel trace. Every such trace must
    # fit the sequence, including any refusal before the corresponding retry.
    def consume(expected, optional=False):
        if events and events[0] == expected:
            events.pop(0)
        elif not optional:
            raise AssertionError((expected, events[:3]))

    consume(b'F11_LIVE_VM_HEARTBEAT')
    rejected = {row[0] for row in record['first_attempt_failures']}
    for index, (action, old, new, word) in enumerate(plan, 1):
        position = f'{index} {action} {old} {new}'
        if index in rejected:
            assert action in (8, 9), position
            consume((action, -7), optional=True)
            consume(f'F11_LIVE_VM_REJECT {position} {word} -7'.encode())
        consume((action, 0), optional=True)
        if index in rejected:
            consume(f'F11_LIVE_VM_RECOVERED {position} {word if old else -3} 0'.encode())
    fault = record['case'].endswith('_fault')
    if not fault:
        consume(b'F11_LIVE_VM_UPDATES_PASS')
    counts = f'F11_LIVE_VM_COUNTS {len(plan)} {len(rejected)}'.encode()
    consume(counts)
    assert not events, events
    if fault:
        assert re.search(rb'\[task\] event=fault pid=\d+ vector=14 rip=0x[0-9a-f]+ '
                         rb'cr2=0x0*52000000 result=killed', reply.split(counts, 1)[1]), reply
    if cpus > 1:
        remote = {action for _, _, action, _, result in record['updates'] if result == 0}
        required = {7, 8} if record['case'].endswith(('read_fault', 'none_fault')) else {7, 8, 9}
        assert required <= remote, ('missing actual remote-owner VM updates', record['case'], required, remote)
    record.update(total=len(plan), first_attempt_passes=len(plan) - len(rejected), recovered_passes=len(rejected))


shared_modes = ('shared_pages', 'shared_pages_write_fault', 'shared_pages_none_fault',
                'shared_pages_exec_fault', 'shared_pages_revoke')


image_modes = ('image_replace', 'image_abort', 'image_revoke', 'image_broker_exit')
view_modes = ('view_normal', 'view_kill', 'view_broker_exit', 'view_parent_revoke',
              *(f'view_retry{phase}' for phase in range(8)))
process_modes = ('process_normal', 'process_fault', 'process_kill', 'process_budget', 'process_abort', 'process_revoke',
                 'process_broker_exit', 'process_parent_revoke', 'process_timeout')


def verify_views(reply, case):
    mode = case.split()[-1]
    assert mode in view_modes
    events = [line for line in reply.splitlines() if b'F13_VIEW_' in line]
    assert len(events) == 2 and events[0] == b'F13_VIEW_PROFILE 11 240 8191 16 16', events
    if mode in view_modes[2:4]:
        rollback = view_modes.index(mode) - 1
        assert events[1] == f'F13_VIEW_ROLLBACK {rollback}'.encode(), events
        return {'case': case, 'rollback': rollback}
    status = re.fullmatch(rb'F13_VIEW_PASS (\d+) (\d+) (\d+) (\d+) (\d+) (-?\d+)', events[1])
    assert status, events
    parent, child, batches, stops, outcome, code = map(int, status.groups())
    assert parent != child and min(parent, child, batches) > 1, events
    expected = list(range(1 + int(mode[-1]), batches, 8)) if mode.startswith('view_retry') else []
    assert stops == len(expected), events
    assert (outcome, code) == ((3, -9) if mode == 'view_kill' else (1, 37)), events
    return {'case': case, 'parent': parent, 'child': child, 'batches': batches,
            'aborted_batches': expected, 'outcome': outcome, 'code': code}


def verify_all_views(records):
    assert [r['case'].split()[-1] for r in records] == list(view_modes)
    batches, = {r['batches'] for r in records if 'batches' in r}
    cancelled = sorted(k for r in records for k in r.get('aborted_batches', ()))
    assert cancelled == list(range(1, batches)), cancelled
    return cancelled


def verify_images(reply, case):
    mode = case.split()[-1]
    events = [line for line in reply.splitlines() if b'F13_IMAGE_' in line]
    assert len(events) == 2 and events[0] == b'F13_IMAGE_PROFILE 10 224 4095 24 4', events
    if mode != 'image_replace':
        rollback = image_modes.index(mode)
        assert events[1] == f'F13_IMAGE_ROLLBACK {rollback}'.encode(), events
        return {'case': case, 'rollback': rollback}
    status = re.fullmatch(rb'F13_IMAGE_CHANGED (\d+) (\d+) (\d+) (\d+) (\d+) (\d+) (\d+)', events[1])
    assert status, events
    pid, current_pid, stage, tid, current_tid, before, after = map(int, status.groups())
    assert pid == current_pid != stage and tid == current_tid and min(pid, stage, tid, before) > 0
    assert after == before + 1
    return {'case': case, 'pid': pid, 'tid': tid, 'stage': stage, 'generation': [before, after]}


def verify_processes(reply, case):
    mode = case.split()[-1]
    events = [line for line in reply.splitlines() if b'F13_PROCESS_' in line]
    budget = None
    captures = None
    if mode == 'process_normal':
        assert len(events) == 3, events
        observed = re.fullmatch(rb'F13_PROCESS_WAITS (\d+) (\d+) 2', events.pop(1))
        assert observed, events
        captures = list(map(int, observed.groups()))
    if mode == 'process_budget':
        assert len(events) == 3, events
        observed = re.fullmatch(rb'F13_PROCESS_BUDGET (\d+) (\d+) (\d+) (\d+)', events.pop(1))
        assert observed, events
        budget = list(map(int, observed.groups()))
        assert 0 < budget[0] == budget[3] < budget[1] == budget[2], budget
    assert len(events) == 2 and events[0] == b'F13_PROCESS_PROFILE 9 208 2047 16 48', events
    if mode in process_modes[:4]:
        status = re.fullmatch(rb'F13_PROCESS_STATUS (\d+) (\d+) (\d+) (\d+) (-?\d+) (\d+) (\d+)', events[1])
        assert status, events
        parent, child, calls, outcome, code, vector, address = map(int, status.groups())
        assert parent != child and min(parent, child, calls) > 1, events
        if captures:
            assert captures[0] == child and captures[1] > 0, captures
        expected = {'process_normal': (1, 37, 0, 0), 'process_fault': (2, 0, 14, 0x52000000),
                    'process_kill': (3, -9, 0, 0), 'process_budget': (1, 37, 0, 0)}[mode]
        assert (outcome, code, vector, address) == expected, events
        if mode == 'process_fault':
            assert re.search(fr'event=fault pid={child} vector=14 rip=0x[0-9a-f]+ cr2=0x0*52000000'.encode(), reply)
        return {'case': case, 'parent': parent, 'child': child, 'batches': calls, 'budget': budget, 'wait_pid_tid': captures,
                'outcome': outcome, 'code': code, 'vector': vector, 'address': address}
    rollback = 1 if mode in ('process_abort', 'process_revoke') else 2 if mode == 'process_broker_exit' else 3
    assert events[1] == f'F13_PROCESS_ROLLBACK {rollback}'.encode(), events
    return {'case': case, 'rollback': rollback}


def verify_shared_pages(reply, case):
    action = shared_modes.index(case.split()[-1])
    events = [line for line in reply.splitlines() if b'F14_SHARED_' in line or b'event=fault' in line]
    assert len(events) == (8 if 0 < action < 4 else 7), events
    profile, hidden, aliases, rebuilt, command = events[:5]
    assert profile == b'F14_SHARED_PROFILE 8 192 1023 4096 1', events
    assert hidden == b'F14_SHARED_INITIAL_NONE 12345 0', events
    match = re.fullmatch(rb'F14_SHARED_ALIASES ([1-9]\d*) 222 333', aliases)
    assert match and rebuilt == b'F14_SHARED_REBUILT 888 666', events
    pid = int(match[1])
    assert command == f'F14_SHARED_ACTION {action}'.encode(), events
    tail = events[5:]
    outcome, code, vector, address, instruction = 1, 0, 0, 0, 0
    if action == 4:
        outcome, code = 3, -9
    elif action:
        fault = re.fullmatch(rb'\[task\] event=fault pid=(\d+) vector=14 rip=0x([0-9a-f]+) '
                             rb'cr2=0x([0-9a-f]+) result=killed tid=[1-9]\d*', tail[0])
        assert fault and int(fault[1]) == pid, events
        tail = tail[1:]
        outcome, vector = 2, 14
        address = 0x52002000 if action == 1 else 0x52000000
        instruction = int(fault[2], 16)
        assert int(fault[3], 16) == address, events
        assert (instruction == address if action == 3 else 0x40000000 <= instruction < 0x40001000), events
    # The waiting controller and the retiring broker can finish in either order.
    status = f'F14_SHARED_STATUS {pid} {outcome} {code} {vector} {address} {instruction}'.encode()
    release = f'F14_SHARED_RELEASE {666 if action else 777}'.encode()
    assert sorted(tail) == sorted([status, release]), events
    return {'case': case, 'pid': pid, 'outcome': outcome, 'code': code, 'vector': vector,
            'address': address, 'instruction': instruction, 'events': [event.decode() for event in events]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 2, 4), default=1)
    parser.add_argument('--integration', action='store_true',
                        help='bounded SMP/mainline checks without the 100-cycle or capacity matrix')
    parser.add_argument('--strict-page-updates', action='store_true',
                        help='fail on a first live VM page update refusal even after verified recovery')
    parser.add_argument('--case', action='append', default=[],
                        help='run only an exact default argument string or its final mode name; repeatable')
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    out = args.output.absolute()
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cases': [], 'cpus': args.cpus, 'strict_page_updates': args.strict_page_updates,
              'scope': 'controlled_contexts_mainline_integration' if args.integration
                       else 'controlled_contexts_static_linux_abi',
              'not_run': ['dynamic_loader', 'wechat', 'signals', 'linux_clone_futex', 'Linux execve',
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
        domain_profile = json.loads((sdk / 'manifest.json').read_text())['execution_domain']
        assert domain_profile['processes'] == {
            'query_operation': 35, 'information_version': 9, 'information_bytes': 208, 'operations': [36, 37],
            'bind_process_child': 2, 'clone_batch_pages': 16, 'status_bytes': 48}, domain_profile
        assert domain_profile['images'] == {
            'query_operation': 38, 'information_version': 10, 'information_bytes': 224, 'operations': [39],
            'bind_image': 4, 'entry_bytes': 24}, domain_profile
        assert domain_profile['process_views'] == {
            'query_operation': 40, 'information_version': 11, 'information_bytes': 240, 'operations': [41],
            'view_batch_pages': 16, 'stack_alignment': 16}, domain_profile
        compiler = 'x86_64-elf-g++'
        report['tools'] = {name: subprocess.check_output([name, '--version'], text=True, env=env).splitlines()[0]
                           for name in (compiler, 'x86_64-elf-as', 'x86_64-elf-ld', 'qemu-system-x86_64')}
        headers = subprocess.check_output([compiler, '-print-file-name=include'], text=True, env=env).strip()
        libgcc = Path(subprocess.check_output([compiler, '-print-libgcc-file-name'], text=True, env=env).strip())
        archives = [sdk / ('lib/' + name) for name in ('libxos.a', 'libxos_loader.a', 'libc.a', 'libm.a')]
        report['link_inputs'] = {path.name: sha(path) for path in [*archives, libgcc, sdk / 'crt0.o', sdk / 'user.ld']}
        names = ['write_exit', 'unknown_call', 'copy_roundtrip', 'native_bypass', 'bad_stack', 'pages_tls',
                 'contexts', 'word_wait', 'live_vm', 'context_frames', 'shared_pages', 'controlled_processes']
        sources = [Path(__file__), root / 'tests/fixtures/mwh/domain_probe.cpp', root / 'tests/fixtures/mwh/linux_probe.ld']
        sources += [root / f'tests/fixtures/mwh/{name}.S' for name in names]
        sources += [root / 'tests/fixtures/mwh/context_frames_broker.hpp']
        sources += [root / 'tests/fixtures/mwh/word_updates_broker.hpp']
        sources += [root / 'tests/fixtures/mwh/shared_pages_broker.hpp']
        sources += [root / 'tests/fixtures/mwh/controlled_processes_broker.hpp']
        entry = root / 'tests/fixtures/mwh/image_entry.S'
        sources += [root / 'tests/fixtures/mwh/controlled_images_broker.hpp', entry]
        sources += [root / 'tests/fixtures/mwh/controlled_views_broker.hpp']
        sources += [root / 'src/user/mwh/page_update.hpp']
        report['sources'] = {str(path.relative_to(root)): sha(path) for path in sources}
        obj = out / 'domain_probe.o'
        entry_obj = out / 'image_entry.o'
        subprocess.run(['x86_64-elf-as', '--64', str(entry), '-o', str(entry_obj)], check=True, env=env)
        binary = out / 'domain_probe.elf'
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, '-fno-builtin', '-nostdinc',
                        '-isystem', str(sdk / 'include'), '-isystem', headers, '-c', str(sources[1]),
                        '-o', str(obj)], check=True, env=env)
        subprocess.run([compiler, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                        '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), str(obj), str(entry_obj), '-Wl,--start-group',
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
                     '/bin/word_wait word_long', '/bin/word_wait word_multi', 'word_stress',
                     '/bin/live_vm live_vm', '/bin/live_vm live_vm_read_fault',
                     '/bin/live_vm live_vm_none_fault', '/bin/live_vm live_vm_unmap_fault', '/bin/context_frames context_frames']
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
                         '/bin/word_wait word_multi', '/bin/live_vm live_vm',
                         '/bin/live_vm live_vm_read_fault', '/bin/live_vm live_vm_none_fault',
                         '/bin/live_vm live_vm_unmap_fault', '/bin/context_frames context_frames']
            async_word_cases = ('/bin/word_wait word_interrupt_first', '/bin/word_wait word_wake_first')
            cases.extend(async_word_cases)
            delay_cases = ('/bin/word_wait word_delay_timeout', '/bin/word_wait word_delay_interrupt',
                           '/bin/word_wait word_delay_broker_exit')
            cases.extend(delay_cases)
            update_cases = ('/bin/word_wait word_update', '/bin/word_wait word_update_same',
                            '/bin/word_wait word_update_interrupt')
            cases.extend(update_cases)
            shared_cases = [f'/bin/shared_pages {mode}' for mode in shared_modes]
            cases.extend(shared_cases)
            process_cases = [f'/bin/controlled_processes {mode}' for mode in process_modes]
            cases.extend(process_cases)
            image_cases = [f'/bin/controlled_processes {mode}' for mode in image_modes]
            cases.extend(image_cases)
            view_cases = [f'/bin/controlled_processes {mode}' for mode in view_modes]
            cases.extend(view_cases)
            default_cases = [*cases, 'exec-file /bin/write_exit']
            if args.case:
                selected = [case for case in cases if case in args.case or
                            (case and case.split()[-1] in args.case)]
                matched = {requested for requested in args.case for case in selected
                           if requested == case or (case and requested == case.split()[-1])}
                assert matched == set(args.case), ('unknown case selection', sorted(set(args.case) - matched))
                cases = selected
                report['scope'] = 'controlled_contexts_selected_cases'
                report['selected_cases'] = cases
                report['omitted_cases'] = [case for case in default_cases if case not in cases]
                report['not_run'].append('full_default_matrix')
            for arguments in cases:
                line = 'exec-driver /bin/domain_probe ' + arguments
                reply = command(guest, line, b'xsh> ', timeout=180 if 'view_retry' in arguments or
                                arguments in ('stress','contexts_stress','word_stress') else
                                70 if arguments == '/bin/word_wait word_long' else 45)
                # Other CPUs may emit a complete reclaim record inside the wait line.
                # Strip only that structured diagnostic; still require the actual exit status.
                status_reply = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', reply)
                live = None
                if 'live_vm' in arguments:
                    live, events = live_vm_trace(reply, arguments)
                    report.setdefault('live_vm_page_updates', []).append(live)
                if b'F11_DOMAIN_PASS' not in reply or b'kind=exited code=0' not in status_reply or b'F11_FAIL' in reply:
                    report['failed_command'] = line
                    try:
                        report['resources_after_failure'] = resources(guest)
                    except Exception as observation:
                        report['failure_observation_error'] = str(observation)
                    raise AssertionError(reply)
                if arguments == '/bin/context_frames context_frames':
                    assert reply.splitlines().count(b'F13_CONTEXT_FRAMES_PASS') == 1, reply
                    rounds = re.findall(rb'^F13_CONTEXT_FRAMES_ROUNDS_PASS (\d+)\r?$', reply, re.M)
                    assert rounds == [b'8'], ('incomplete worker restores', rounds)
                    report['frame_worker_rounds'] = int(rounds[0])
                    assert b'F13_CONTEXT_FRAMES_HEARTBEAT' in reply, 'no actual computing context peer'
                if arguments in update_cases:
                    assert b'F13_WORD_UPDATE_PASS' in reply, reply
                if arguments in process_cases:
                    report.setdefault('processes', []).append(verify_processes(reply, arguments))
                if arguments in image_cases:
                    report.setdefault('images', []).append(verify_images(reply, arguments))
                if arguments in view_cases:
                    report.setdefault('views', []).append(verify_views(reply, arguments))
                if arguments in shared_cases:
                    report.setdefault('shared_pages', []).append(verify_shared_pages(reply, arguments))
                if arguments in async_word_cases or arguments in update_cases:
                    captures = [list(map(int, item)) for item in re.findall(
                        rb'\[domain\] event=interrupt_capture kind=(\d+) cpu=(\d+) owner=(\d+) tid=(\d+)', reply)]
                    word_captures = [item for item in captures if item[0] == 2]
                    expected = int(arguments in (async_word_cases[0], update_cases[2]))
                    assert len(word_captures) == expected, (arguments, captures)
                    report.setdefault('word_interrupt_captures', []).append({'case': arguments, 'captures': captures})
                if arguments in delay_cases:
                    if arguments != delay_cases[2]:
                        assert b'F13_DEADLINE_PASS' in reply, reply
                    captures = [list(map(int, item)) for item in re.findall(
                        rb'\[domain\] event=interrupt_capture kind=(\d+) cpu=(\d+) owner=(\d+) tid=(\d+)', reply)]
                    assert [kind for kind, *_ in captures if kind != 1] == ([3] if arguments == delay_cases[1] else [])
                    report.setdefault('deadline_captures', []).append({'case': arguments, 'captures': captures})
                if live is not None:
                    verify_live_vm(reply, live, events, args.cpus)
                after = resources(guest)
                for _ in range(20):
                    if after == baseline:
                        break
                    pump(guest, 0.1)
                    after = resources(guest)
                assert after == baseline, (baseline, after)
                status = 'passed'
                if live is not None:
                    status = 'passed_after_recovery' if live['recovered_passes'] else 'passed_first_attempt'
                    live['status'] = status
                    if args.strict_page_updates and live['recovered_passes']:
                        live['status'] = 'failed_strict_page_updates'
                        report['failed_command'] = line
                        report['resources_after_failure'] = after
                        raise AssertionError(('strict page update refusal', arguments, live['first_attempt_failures']))
                report['cases'].append({'command': line, 'status': status, 'after': after})
                print('PASS_AFTER_RECOVERY' if status == 'passed_after_recovery' else 'PASS',
                      arguments or 'write_exit + unknown_call', flush=True)
            if all(case in cases for case in view_cases):
                report['view_cancelled_batches'] = verify_all_views(report['views'])
            if not args.case:
                reply = command(guest, 'exec-file /bin/write_exit', b'xsh> ', timeout=45)
                assert b'kind=killed' in reply and b'MWH_WRITE_RETURN_OK' not in reply, reply
                assert resources(guest) == baseline
                report['cases'].append({'command': 'exec-file /bin/write_exit', 'status': 'passed_unbound_syscall_refused'})
            report['activity_wait_cpus'] = sorted({int(cpu) for cpu in re.findall(
                rb'\[domain\] event=activity_wait cpu=(\d+) generation=\d+', guest.output)})
            report['frame_restores'] = [list(map(int, item)) for item in re.findall(
                rb'\[domain\] event=frame_restore cpu=(\d+) owner=(\d+) generation=(\d+)', guest.output)]
            if '/bin/context_frames context_frames' in cases:
                assert report['frame_restores'], 'no observed controlled context restore'
                if args.cpus > 1:
                    assert any(cpu != owner for cpu, owner, generation in report['frame_restores']), \
                        ('no observed remote-owner context restore', report['frame_restores'])
            if any('word_' in case and case not in async_word_cases for case in cases):
                assert report['activity_wait_cpus'], 'no observed execution-domain broker blocking wait'
            if args.integration and args.cpus > 1 and not args.case:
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
