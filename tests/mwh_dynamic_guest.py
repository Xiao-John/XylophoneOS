#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run locked Ubuntu dynamic programs through MWH in a source-bound XOS guest."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from boot_smoke import Guest
from build_mwh import build
from make_work_disk import create_fat32
from process_smoke import command, resources
from process_wait_any_guest import system_identity, verify_system_identity
from prepare_mwh_thread_inputs import build_probe, verify as verify_thread_inputs
from task_smoke import pump
from work_disk import transfer


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


pthread_markers = (b'MWH_PTHREAD_MUTEX_TLS_JOIN_PASS', b'MWH_PTHREAD_CONDITION_JOIN_PASS',
                   b'MWH_PTHREAD_CONDITION_TIMEOUT_PASS', b'MWH_PTHREAD_SIGNAL_MASK_PASS',
                   b'MWH_PTHREAD_BLOCKING_JOIN_PASS', b'MWH_PTHREAD_ROBUST_OWNER_DEATH_PASS',
                   b'MWH_PTHREAD_PASS')
signal_marker = b'MWH_SIGNAL_PROBE_PASS'
async_signal_markers = (b'MWH_ASYNC_SIGNAL_RUNNING_PASS', b'MWH_ASYNC_SIGNAL_WAIT_PASS',
                        b'MWH_ASYNC_SIGNAL_PROBE_PASS')
restart_trials = {
    # result, actual parks, signal deliveries, rewound frames, futex calls including wake
    'PLAIN': (-4, 1, 1, 0, 1),
    'REPEAT': (0, 3, 2, 2, 4),
    'CHANGED': (-11, 1, 1, 1, 2),
    'RELATIVE': (-4, 1, 1, 0, 1),
    'ABSOLUTE': (-4, 1, 1, 0, 1),
    'EDIT': (37, 1, 1, 1, 1),
    'ALTSTACK': (0, 3, 2, 2, 4),
}
restart_markers = tuple(f'MWH_RESTART_{name}_PASS'.encode() for name in restart_trials) + (b'MWH_RESTART_PROBE_PASS',)
altstack_markers = (b'MWH_ALTSTACK_ISOLATION_PASS', b'MWH_ALTSTACK_NESTED_PASS',
                    b'MWH_ALTSTACK_AUTODISARM_PASS', b'MWH_ALTSTACK_ACTIVE_EDIT_REFUSED_PASS',
                    b'MWH_ALTSTACK_EDIT_PASS', b'MWH_ALTSTACK_PROBE_PASS')
sleep_trials = ('NANOSLEEP', 'REALTIME', 'ABSOLUTE', 'BAD_OUTPUT')
sleep_markers = ((b'MWH_SLEEP_TIMERS_PASS',) + tuple(f'MWH_SLEEP_{trial}_PASS'.encode() for trial in sleep_trials)
                 + (b'MWH_SLEEP_PROBE_PASS',))
suspend_trials = ('PENDING', 'TEMPORARY', 'PAUSE')
suspend_markers = tuple(f'MWH_SUSPEND_{trial}_PASS'.encode() for trial in suspend_trials) + (b'MWH_SUSPEND_PROBE_PASS',)
wake_op_trials = {'MATCH': (2, 7), 'MISS': (1, 0), 'SAME': (2, 6), 'NEGATIVE': (2, 2),
                  'FIRST_SHARED': (1, 7), 'SECOND_SHARED': (1, 7)}
wake_op_markers = ((b'MWH_WAKE_OP_ARITHMETIC_PASS',) +
                   tuple(f'MWH_WAKE_OP_{trial}_PASS'.encode() for trial in wake_op_trials) +
                   (b'MWH_WAKE_OP_PROBE_PASS',))
capacity_markers = (b'MWH_CAPACITY_PEAK', b'MWH_CAPACITY_RELEASE', b'MWH_CAPACITY_PROBE_PASS')
sigwait_markers = (b'MWH_SIGWAIT_PENDING_PASS', b'MWH_SIGWAIT_TARGET_PASS', b'MWH_SIGWAIT_SHARED_PASS',
                   b'MWH_SIGWAIT_TIMEOUT_PASS', b'MWH_SIGWAIT_OTHER_PASS', b'MWH_SIGWAIT_IGNORED_PASS',
                   b'MWH_SIGWAIT_PROBE_PASS')


interrupt_capture = rb'\[domain\] event=interrupt_capture kind=\d+ cpu=\d+ owner=\d+ tid=\d+\r?\n'


def target_text(reply):
    # A real short write can split an application line around broker diagnostics.
    # Reassemble its text for marker matching; keep the raw stream for evidence.
    # A remote resume can be emitted after a returned write and before its
    # continuation. Match only that complete trace at the write boundary.
    reply = re.sub(rb'(MWH_RESULT 256\r?\n)'
                   rb'\[domain\] event=remote_resume cpu=\d+ owner=\d+ generation=\d+\r?\n'
                   rb'(?=MWH_SYSCALL (?:1|20)\r?\n)', rb'\1', reply)
    # Another thread can wake a parked reader between two output chunks.
    reply = re.sub(rb'(MWH_SYSCALL \d+\r?\n)(?:' + interrupt_capture + rb')+(?=MWH_RESULT )', rb'\1', reply)
    return re.sub(rb'MWH_(?:(?:SYSCALL|RESULT|MMAP_FLAGS|FUTEX_OP|FUTEX_ADDRESS|FUTEX_VALUE|'
                  rb'FUTEX_PARKED|CLEAR_TID_ADDRESS|CLEAR_TID_WAKE|SIGNAL_DELIVER|SIGNAL_RETURN|'
                  rb'SIGNAL_ASYNC_RUNNING|SIGNAL_ASYNC_WAIT|SIGNAL_RESTART|SLEEP_PARKED|SIGNAL_ASYNC_SLEEP|'
                  rb'SIGWAIT_PARKED|SIGWAIT_INTERRUPT|SIGWAIT_DEQUEUE|'
                  rb'EVENTFD_READ_PARKED|EVENTFD_WRITE_PARKED|EVENTFD_INTERRUPT|EVENTFD_WAKE|'
                  rb'POLL_PARKED|POLL_INTERRUPT|POLL_WAKE|'
                  rb'EPOLL_PARKED|EPOLL_INTERRUPT|EPOLL_WAKE|PWAIT_TIMEOUT|PWAIT_SIGSETSIZE|'
                  rb'SOCKET_PARK|SOCKET_INTERRUPT|SOCKET_WAKE|'
                  rb'MEMFD_SHARE|MEMFD_UNMAP|PAGE_RESOURCE|PAGE_RETRY_RESULT|'
                  rb'PIPE_PARK|PIPE_INTERRUPT|PIPE_WAKE|'
                  rb'CLONE_TREE_PROCESSES|CLONE_TREE_THREADS|CLONE_TREE_LIMIT|'
                  rb'SUSPEND_PARKED|SIGNAL_ASYNC_SUSPEND) -?\d+|'
                  rb'UNSUPPORTED syscall=-?\d+)\r?\n', b'', reply)


def pthread_evidence(reply):
    application = target_text(reply)
    for marker in pthread_markers:
        assert marker in application, ('missing pthread behavior', marker, reply[-8000:])
    for number in (56, 202, 273, 60):
        assert f'MWH_SYSCALL {number}\n'.encode() in reply, ('missing actual pthread syscall', number)
    parked = [int(value) for value in re.findall(rb'MWH_FUTEX_PARKED (\d+)\r?\n', reply)]
    evidence = {'parked_addresses': parked}
    for name in ('MUTEX', 'CONDITION'):
        matches = re.findall(f'MWH_PTHREAD_{name}_RANGE ('.encode() + rb'\d+) (\d+)\r?\n', application)
        assert len(matches) == 1, ('missing object address range', name)
        address, size = map(int, matches[0])
        observed = [word for word in parked if address <= word < address + size]
        assert observed, ('no successful wait within actual pthread object', name, address, parked)
        evidence[name.lower()] = {'address': address, 'bytes': size, 'parked_addresses': observed}
    clear_addresses = [int(value) for value in re.findall(rb'MWH_CLEAR_TID_ADDRESS (\d+)\r?\n', reply)]
    join_addresses = sorted(set(parked) & set(clear_addresses))
    assert join_addresses, ('pthread join never parked on clear_child_tid', parked, clear_addresses)
    evidence['join_parked_addresses'] = join_addresses
    evidence['clear_tid_wakes'] = [int(value) for value in re.findall(rb'MWH_CLEAR_TID_WAKE (\d+)\r?\n', reply)]
    return evidence


def signal_evidence(reply):
    delivered = [int(value) for value in re.findall(rb'MWH_SIGNAL_DELIVER (\d+)\r?\n', reply)]
    returned = [int(value) for value in re.findall(rb'MWH_SIGNAL_RETURN (\d+)\r?\n', reply)]
    assert delivered and sorted(delivered) == sorted(returned), ('unpaired signal frames', delivered, returned)
    return {'delivered': delivered, 'returned': returned}


def async_signal_evidence(reply):
    application = target_text(reply)
    assert all(marker in application for marker in async_signal_markers), application[-8000:]

    def app_value(label):
        matches = re.findall(b'MWH_ASYNC_SIGNAL_' + label + rb' (\d+)\r?\n', application)
        assert len(matches) == 1, ('missing or repeated async fixture value', label, matches)
        return int(matches[0])

    running_tid = app_value(b'RUNNING_TID')
    waiting_tid = app_value(b'WAIT_TID')
    wait_word = app_value(b'WAIT_ADDRESS')
    assert running_tid > 1 and waiting_tid > 1 and running_tid != waiting_tid, (running_tid, waiting_tid)
    running = list(re.finditer(rb'MWH_SIGNAL_ASYNC_RUNNING (\d+)\r?\n', reply))
    waiting = list(re.finditer(rb'MWH_SIGNAL_ASYNC_WAIT (\d+)\r?\n', reply))
    assert [int(match[1]) for match in running] == [running_tid], ('running capture', running_tid, running)
    assert [int(match[1]) for match in waiting] == [waiting_tid], ('wait capture', waiting_tid, waiting)
    parks = [match for match in re.finditer(rb'MWH_FUTEX_PARKED (\d+)\r?\n', reply)
             if int(match[1]) == wait_word]
    assert len(parks) == 1 and running[0].start() < parks[0].start() < waiting[0].start(), (
        'fixture word must already be parked before capture', wait_word, parks)

    evidence = signal_evidence(reply)
    assert evidence['delivered'] == [10, 10] and evidence['returned'] == [10, 10], evidence
    return {**evidence, 'running_tid': running_tid, 'waiting_tid': waiting_tid,
            'parked_word_address': wait_word, 'park_preceded_wait_interrupt': True}


def restart_evidence(reply):
    application = target_text(reply)
    observed = {}
    delivered_tids = []
    restarted_tids = []
    for name, (result, parks, deliveries, restarts, calls) in restart_trials.items():
        matches = re.findall(f'MWH_RESTART_{name}_PASS '.encode() + rb'(\d+) (\d+) (-?\d+)\r?\n', application)
        assert len(matches) == 1, (name, matches, application[-2500:])
        tid, address, returned = map(int, matches[0])
        assert tid > 1 and returned == result, (name, tid, returned)
        park_positions = [item.start() for item in re.finditer(rb'MWH_FUTEX_PARKED (\d+)\r?\n', reply)
                          if int(item[1]) == address]
        capture_positions = [item.start() for item in re.finditer(rb'MWH_SIGNAL_ASYNC_WAIT (\d+)\r?\n', reply)
                             if int(item[1]) == tid]
        assert len(park_positions) == parks and len(capture_positions) == deliveries, (name, parks, capture_positions)
        for index, position in enumerate(capture_positions):
            assert park_positions[index] < position, (name, park_positions, capture_positions)
            if index + 1 < parks:
                assert position < park_positions[index + 1], (name, park_positions, capture_positions)
        actual_calls = len(re.findall(f'MWH_FUTEX_ADDRESS {address}'.encode() + rb'\r?\n', reply))
        assert actual_calls == calls, (name, actual_calls, calls)
        delivered_tids.extend([tid] * deliveries)
        restarted_tids.extend([tid] * restarts)
        observed[name] = {'tid': tid, 'address': address, 'result': returned, 'parks': len(park_positions),
                          'captures': len(capture_positions), 'futex_calls': actual_calls}
    assert len({item['tid'] for item in observed.values()}) == len(restart_trials)
    assert len({item['address'] for item in observed.values()}) == len(restart_trials)
    assert [int(value) for value in re.findall(rb'MWH_SIGNAL_ASYNC_WAIT (\d+)\r?\n', reply)] == delivered_tids
    assert [int(value) for value in re.findall(rb'MWH_SIGNAL_RESTART (\d+)\r?\n', reply)] == restarted_tids
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10] * len(delivered_tids), frames
    return {**frames, 'trials': observed, 'restarted_tids': restarted_tids}


def altstack_evidence(reply):
    application = target_text(reply)
    assert all(application.count(marker) == 1 for marker in altstack_markers), application[-2500:]
    evidence = signal_evidence(reply)
    assert evidence['delivered'] == [10, 12, 10, 12, 10, 10, 10, 10, 10], evidence
    assert evidence['returned'] == [12, 10, 12, 10, 10, 10, 10, 10, 10], evidence
    evidence['stack_syscalls'] = len(re.findall(rb'MWH_SYSCALL 131\r?\n', reply))
    assert evidence['stack_syscalls'] >= 20, evidence
    for name in ('NESTED', 'AUTODISARM'):
        matches = re.findall(f'MWH_ALTSTACK_{name}_PASS '.encode() + rb'(\d+) (\d+) (\d+) (\d+)\r?\n', application)
        assert len(matches) == 1, (name, matches)
        address, size, outer, inner = map(int, matches[0])
        assert address <= inner < outer < address + size and size == 65536, (name, matches)
        evidence[name.lower()] = {'address': address, 'bytes': size, 'outer': outer, 'inner': inner}
    return evidence


def sleep_evidence(reply):
    application = target_text(reply)
    assert all(application.count(marker) == 1 for marker in sleep_markers), application[-2500:]
    evidence = signal_evidence(reply)
    assert evidence['delivered'] == evidence['returned'] == [10] * len(sleep_trials), evidence
    assert b'MWH_SIGNAL_RESTART ' not in reply and b'MWH_SIGNAL_ASYNC_RUNNING ' not in reply
    assert b'MWH_SYSCALL 35\n' in reply and b'MWH_SYSCALL 230\n' in reply
    events = [(label, int(tid)) for label, tid in
              re.findall(rb'MWH_(SLEEP_PARKED|SIGNAL_ASYNC_SLEEP) (\d+)\r?\n', reply)]
    main_parks = events.count((b'SLEEP_PARKED', 1))
    assert 1 <= main_parks <= 3, events
    expected = [(b'SLEEP_PARKED', 1)] * main_parks
    trials = {}
    for name in sleep_trials:
        matches = re.findall(f'MWH_SLEEP_{name}_PASS '.encode() + rb'(\d+) (\d+) (-?\d+) (-?\d+)\r?\n', application)
        assert len(matches) == 1, (name, matches)
        tid, error, seconds, nanoseconds = map(int, matches[0])
        assert tid > 1 and error == (14 if name == 'BAD_OUTPUT' else 4), (name, matches)
        if name in ('ABSOLUTE', 'BAD_OUTPUT'):
            assert (seconds, nanoseconds) == (-7, -9), (name, matches)
        else:
            assert 0 <= nanoseconds < 10**9 and 0 < seconds * 10**9 + nanoseconds < 60 * 10**9, (name, matches)
        expected.extend([(b'SLEEP_PARKED', tid), (b'SIGNAL_ASYNC_SLEEP', tid)])
        trials[name] = {'tid': tid, 'errno': error, 'remainder': [seconds, nanoseconds]}
    assert events == expected and len({trial['tid'] for trial in trials.values()}) == len(trials), events
    return {**evidence, 'main_parks': main_parks, 'trials': trials}


def suspend_evidence(reply):
    application = target_text(reply)
    assert all(application.count(marker) == 1 for marker in suspend_markers), application[-2500:]
    evidence = signal_evidence(reply)
    assert evidence['delivered'] == evidence['returned'] == [10, 10, 12, 12], evidence
    assert b'MWH_SIGNAL_RESTART ' not in reply and b'MWH_SIGNAL_ASYNC_RUNNING ' not in reply
    assert len(re.findall(rb'MWH_SYSCALL 130\r?\n', reply)) == 4
    assert len(re.findall(rb'MWH_SYSCALL 34\r?\n', reply)) == 1
    events = [(label, int(tid)) for label, tid in
              re.findall(rb'MWH_(SUSPEND_PARKED|SIGNAL_ASYNC_SUSPEND) (\d+)\r?\n', reply)]
    expected = []
    trials = {}
    for name in suspend_trials:
        matches = re.findall(f'MWH_SUSPEND_{name}_PASS '.encode() + rb'(\d+) (\d+) (\d+) (\d+)\r?\n', application)
        assert len(matches) == 1, (name, matches)
        tid, error, first, deferred = map(int, matches[0])
        assert tid > 1 and error == 4 and first == 1 and deferred == int(name == 'TEMPORARY'), (name, matches)
        if name != 'PENDING':
            expected.extend([(b'SUSPEND_PARKED', tid), (b'SIGNAL_ASYNC_SUSPEND', tid)])
        trials[name] = {'tid': tid, 'errno': error, 'first': first, 'deferred': deferred}
    assert events == expected and len({t['tid'] for t in trials.values()}) == len(trials), events
    return {**evidence, 'trials': trials, 'suspended_tids': [tid for label, tid in events if label == b'SUSPEND_PARKED']}


def wake_op_evidence(reply):
    application = target_text(reply)
    assert all(application.count(marker) == 1 for marker in wake_op_markers), application[-2500:]
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10], frames
    parks = [int(address) for address in re.findall(rb'MWH_FUTEX_PARKED (\d+)\r?\n', reply)]
    calls = [tuple(map(int, values)) for values in re.findall(
        rb'MWH_FUTEX_OP 133\r?\nMWH_FUTEX_ADDRESS (\d+)\r?\nMWH_FUTEX_VALUE \d+\r?\nMWH_RESULT (-?\d+)\r?\n', reply)]
    trials, unique_tids, addresses = {}, set(), set()
    for name, expected in wake_op_trials.items():
        rows = re.findall(f'MWH_WAKE_OP_{name}_PASS '.encode() +
                          rb'(\d+) (\d+) (\d+) (\d+) (\d+) (\d+)\r?\n', application)
        assert len(rows) == 1, (name, rows)
        tid, peer, first, second, count, value = map(int, rows[0])
        assert min(tid, peer) > 1 and (count, value) == expected, (name, rows)
        assert second == first + (0 if name == 'SAME' else 4) and not ({first, second} & addresses)
        unique_tids.update([tid, peer])
        addresses.update([first, second])
        observed = [address for address in parks if address in (first, second)]
        expected_parks = [first, second] + ([first] if name == 'MATCH' else [])
        assert sorted(observed) == sorted(expected_parks), (name, observed)
        results = [result for address, result in calls if address == first]
        assert results == ([-14, count] if name == 'MATCH' else [count]), (name, results, calls)
        trials[name] = {'tids': [tid, peer], 'words': [first, second], 'parked': observed,
                        'wake_results': results, 'new_value': value}
    assert len(unique_tids) == 2 * len(trials)
    restarted = trials['MATCH']['tids'][0]
    for event in (b'SIGNAL_ASYNC_WAIT', b'SIGNAL_RESTART'):
        assert re.findall(rb'MWH_' + event + rb' (\d+)\r?\n', reply) == [str(restarted).encode()]
    first = trials['MATCH']['words'][0]
    before, after = reply.split(b'MWH_SIGNAL_RESTART ')
    park = f'MWH_FUTEX_PARKED {first}'.encode() + rb'\r?\n'
    assert len(re.findall(park, before)) == len(re.findall(park, after)) == 1
    return {**frames, 'trials': trials, 'restarted_tid': restarted}


def capacity_evidence(reply):
    application = target_text(reply)
    assert all(application.count(marker) == 1 for marker in capacity_markers), application[-2500:]
    peak = re.findall(rb'MWH_CAPACITY_PEAK (\d+) (\d+) (\d+) (\d+)\r?\n', application)
    release = re.findall(rb'MWH_CAPACITY_RELEASE (\d+) (\d+) (\d+) (\d+) (\d+)\r?\n', application)
    assert len(peak) == len(release) == 1
    workers, error, first, second = map(int, peak[0])
    count, low, middle, high, next_tid = map(int, release[0])
    assert (workers, error, count) == (125, 11, 125) and second == first + 4
    assert (low, middle, high, next_tid) == (2, 65, 126, 127)
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10] * 3
    selected = [low, middle, high]
    for event in (b'SIGNAL_ASYNC_WAIT', b'SIGNAL_RESTART'):
        assert [int(tid) for tid in re.findall(rb'MWH_' + event + rb' (\d+)\r?\n', reply)] == selected
    clones = [int(value) for value in re.findall(rb'MWH_SYSCALL 56\r?\nMWH_RESULT (-?\d+)\r?\n', reply)]
    assert clones == list(range(2, 127)) + [-11, 127], clones
    # Both the limit check and the targeted signals must happen with all
    # original waits already in the kernel. Only the three returns repark.
    assert b'MWH_SIGNAL_ASYNC_RUNNING ' not in reply
    before, after = re.split(rb'MWH_SYSCALL 56\r?\nMWH_RESULT -11\r?\n', reply)
    budget = re.findall(rb'MWH_CLONE_TREE_PROCESSES (\d+)\r?\nMWH_CLONE_TREE_THREADS (\d+)\r?\n'
                        rb'MWH_CLONE_TREE_LIMIT (\d+)\r?\n', after)
    assert budget == [(b'3', b'128', b'128')], budget
    processes, used, limit = map(int, budget[0])
    assert used == workers + 1 + 2  # main, workers, launcher and broker

    def parks(data):
        return [int(word) for word in re.findall(rb'MWH_FUTEX_PARKED (\d+)\r?\n', data)]

    initial = parks(before)
    assert len(initial) == workers and (initial.count(first), initial.count(second)) == (63, 62)
    retry = [word for word in parks(after) if word in (first, second)]
    assert retry == [first, second, first], retry
    # Attribute each re-entry to its own signal return before the next signal.
    intervals = after.split(b'MWH_SIGNAL_RESTART ')[1:]
    for interval, word in zip(intervals, retry, strict=True):
        delivered, resumed = interval.split(b'MWH_SIGNAL_RETURN 10')
        assert not parks(delivered)
        assert [addr for addr in parks(resumed) if addr in (first, second)] == [word]
    updates = re.findall(rb'MWH_FUTEX_OP 133\r?\nMWH_FUTEX_ADDRESS (\d+)\r?\n'
                         rb'MWH_FUTEX_VALUE 2147483647\r?\nMWH_RESULT (-?\d+)\r?\n', after)
    assert updates == [(str(first).encode(), b'125')], updates
    exits, sample = re.split(rb'MWH_SYSCALL 56\r?\nMWH_RESULT 127\r?\n', after)
    clears = re.findall(rb'MWH_CLEAR_TID_ADDRESS (\d+)\r?\nMWH_CLEAR_TID_WAKE ([01])\r?\n', exits)
    assert len(clears) == len({address for address, _ in clears}) == workers
    assert len(re.findall(rb'MWH_CLEAR_TID_ADDRESS (\d+)\r?\nMWH_CLEAR_TID_WAKE ([01])\r?\n', sample)) == 1
    return {**frames, 'tree_processes': processes, 'tree_threads': used, 'tree_thread_limit': limit,
            'worker_clears': len(clears), 'worker_join_wakes': sum(int(woke) for _, woke in clears),
            'peak_including_main': workers + 1, 'extra_pthread_error': error,
            'first_rejected_context': workers + 2, 'words': [first, second],
            'initial_parks': [initial.count(first), initial.count(second)], 'targeted_tids': selected,
            'reparked': retry, 'combined_wake': count, 'new_tid_after_joins': next_tid}


def sigwait_evidence(reply):
    application = target_text(reply)
    assert all(application.count(marker) == 1 for marker in sigwait_markers), application[-2400:]
    assert re.search(rb'MWH_SIGWAIT_TARGET_PASS 2 10\r?\n', application)
    assert re.search(rb'MWH_SIGWAIT_SHARED_PASS 3 4\r?\n', application)
    elapsed = re.findall(rb'MWH_SIGWAIT_TIMEOUT_PASS 5 11 (\d+)\r?\n', application)
    assert len(elapsed) == 1 and int(elapsed[0]) >= 80000000
    assert re.search(rb'MWH_SIGWAIT_OTHER_PASS 6 4\r?\n', application)
    assert re.search(rb'MWH_SIGWAIT_IGNORED_PASS 7 10\r?\n', application)

    def events(name):
        return [int(value) for value in re.findall(rb'MWH_' + name + rb' (\d+)\r?\n', reply)]

    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [12]
    assert b'MWH_SIGNAL_RESTART ' not in reply
    assert len(re.findall(rb'MWH_SYSCALL 128\r?\n', reply)) == 18
    parked = events(b'SIGWAIT_PARKED')
    captured = events(b'SIGWAIT_INTERRUPT')
    taken = events(b'SIGWAIT_DEQUEUE')
    assert sorted(parked) == [1, 2, 3, 4, 5, 5, 6], parked
    assert sorted(captured) == [1, 2, 3, 4, 6], captured
    running = events(b'SIGNAL_ASYNC_RUNNING')
    assert running == [5], running
    assert taken == [10] * 8, taken
    assert re.search(rb'MWH_SIGWAIT_PARKED 1\r?\n.*MWH_SYSCALL 62\r?\n.*'
                     rb'MWH_SIGWAIT_DEQUEUE 10\r?\n.*MWH_SIGWAIT_INTERRUPT 1\r?\n.*'
                     rb'MWH_SYSCALL 128\r?\nMWH_RESULT -11\r?\n', reply, re.S)
    # Private and shared pending items, then the consumed item whose info
    # output failed. Only the first park and later calls may block.
    before = reply.split(b'MWH_SIGWAIT_PARKED ')[0]
    results = re.findall(rb'MWH_SYSCALL 128\r?\n(?:MWH_SIGWAIT_DEQUEUE 10\r?\n)?MWH_RESULT (-?\d+)\r?\n', before)
    assert [int(value) for value in results] == [-22, -14, -14, -22, 10, 10, -11, -14, -11], results
    assert re.search(rb'MWH_SIGWAIT_PARKED 5\r?\n.*MWH_SIGWAIT_PARKED 5\r?\n.*'
                     rb'MWH_SIGNAL_ASYNC_RUNNING 5\r?\n.*'
                     rb'MWH_SYSCALL 128\r?\nMWH_SIGWAIT_DEQUEUE 10\r?\nMWH_RESULT 10\r?\n', reply, re.S)
    return {**frames, 'parked_tids': parked, 'interrupted_tids': captured,
            'running_after_timeout': running, 'dequeued': taken,
            'initial_results': [int(value) for value in results], 'timeout_ns': int(elapsed[0])}


fd_markers = (b'MWH_FD_OFFSET_PASS', b'MWH_FD_FLAGS_PASS', b'MWH_FD_REPLACE_PASS',
              b'MWH_FD_THREAD_PASS', b'MWH_FD_MAP_PASS', b'MWH_FD_WRITEV_PASS', b'MWH_FD_PROBE_PASS')


def descriptor_text(reply, markers):
    application = target_text(reply)
    lines = application.splitlines()
    for marker in markers:
        assert application.count(marker) == 1, (marker, application[-1600:])
        assert any(re.fullmatch(marker + rb'(?: -?\d+)*', line) for line in lines), marker
    return application


def syscall_start(reply, number):
    match = re.search(rb'MWH_SYSCALL ' + str(number).encode() + rb'\r?\n', reply)
    assert match, number
    return match.start()


def syscall_results(reply):
    # A parked call has no inline result. Keep its boundary even when the
    # next syscall from a sibling completes immediately.
    calls = re.split(rb'MWH_SYSCALL (\d+)\r?\n', reply)
    results = {}
    for number, body in zip(calls[1::2], calls[2::2]):
        returned = re.findall(rb'MWH_RESULT (-?\d+)\r?\n', body)
        assert len(returned) <= 1, (number, returned)
        if returned:
            results.setdefault(int(number), []).append(int(returned[0]))
    return results


def fd_evidence(reply):
    application = descriptor_text(reply, fd_markers)
    assert re.search(rb'MWH_FD_THREAD_PASS 2\r?\n', application)
    # The loader also reads the rootfs. Isolate the test after its two opens.
    start = syscall_start(reply, 32)
    opens = syscall_results(reply[:start])[257]
    assert opens[-2:] == [3, 4], opens
    results = syscall_results(reply[start:])
    expected = {
        32: [5, 3, 3], 33: [5, -9, 4], 292: [-22, -22, 16],
        8: [3, 1, 4, 2, -22, 4, 5, 1, 4, 4], 17: [4], 56: [2], 20: [19],
        72: [1, 0, 0, 0, 1, 0, 32768, 0, 34816, 32768, 0, 32768, 16, 17, 0, 1,
             -22, 1, 0, 1, 0, -9, 0, 34816],
        0: [1, 2, 2, 3, 1, 1, 1, 2],
    }
    for number, values in expected.items():
        assert results.get(number) == values, (number, results.get(number))
    assert results[3][-2:] == [-9, 0]
    assert results.get(5, []) + results.get(262, []) == [0, 0]
    assert re.search(rb'MWH_MMAP_FLAGS 2\r?\n', reply[start:]) and results[11][-1] == 0
    assert re.search(rb'MWH_SYSCALL 20\r?\nMWH_FD_WRITEV_PASS\r?\nMWH_RESULT 19\r?\n', reply)
    return {'opened': opens[-2:], 'worker_tid': 2, 'syscall_results': results}


eventfd_markers = tuple(b'MWH_EVENTFD_' + name + b'_PASS' for name in (
    b'COUNTER', b'SEMAPHORE', b'READ', b'WRITE', b'REUSE', b'EINTR', b'RESTART', b'PROBE'))


def eventfd_evidence(reply):
    application = descriptor_text(reply, eventfd_markers)
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10, 10]
    trials = {}
    for tid, (name, value) in enumerate((('READ', 11), ('WRITE', 13), ('REUSE', 17),
                                        ('EINTR', 0), ('RESTART', 19)), 2):
        result = -4 if name == 'EINTR' else 8
        marker = f'MWH_EVENTFD_{name}_PASS {tid} {result} {value}'.encode()
        assert re.search(marker + rb'\r?\n', application), marker
        trials[name] = {'tid': tid, 'result': result, 'value': value}
    observed = {}
    for event, expected in [('EVENTFD_READ_PARKED', [2, 4, 5, 6, 6]), ('EVENTFD_WRITE_PARKED', [3]),
                            ('EVENTFD_WAKE', [2, 3, 4, 6]), ('EVENTFD_INTERRUPT', [5, 6]),
                            ('SIGNAL_RESTART', [6])]:
        tids = [int(x) for x in re.findall(b'MWH_' + event.encode() + rb' (\d+)\r?\n', reply)]
        assert tids == expected, (event, tids)
        observed[event.lower()] = tids
    assert re.search(rb'MWH_EVENTFD_READ_PARKED 6\r?\n.*MWH_SIGNAL_RESTART 6\r?\n.*'
                     rb'MWH_SIGNAL_RETURN 10\r?\n.*MWH_SYSCALL 0\r?\n'
                     rb'MWH_EVENTFD_READ_PARKED 6\r?\n.*MWH_EVENTFD_WAKE 6\r?\n', reply, re.S)
    order = re.findall(rb'MWH_EVENTFD_(READ_PARKED|WRITE_PARKED|WAKE|INTERRUPT) \d+\r?\n', reply)
    assert order == [b'READ_PARKED', b'WAKE', b'WRITE_PARKED', b'WAKE', b'READ_PARKED', b'WAKE',
                     b'READ_PARKED', b'INTERRUPT', b'READ_PARKED', b'INTERRUPT', b'READ_PARKED', b'WAKE'], order
    results = syscall_results(reply[syscall_start(reply, 284):])
    for number, values in [(284, [3]), (290, [-22] + [3] * 8), (32, [4] * 6),
                           (72, [1, 0, 2050] + [0] * 5), (56, [2, 3, 4, 5, 6])]:
        assert results.get(number) == values, (number, results.get(number))
    return {**frames, **observed, 'trials': trials, 'eventfd2_results': results[290]}


poll_markers = tuple(b'MWH_POLL_' + name + b'_PASS' for name in (
    b'MIXED', b'COUNTER', b'TIMEOUT', b'READ', b'WRITE', b'EINTR', b'PROBE'))


def poll_evidence(reply):
    application = descriptor_text(reply, poll_markers)
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10]
    assert b'MWH_SIGNAL_RESTART ' not in reply
    assert re.search(rb'MWH_POLL_READ_PASS 2 2\r?\n', application)
    assert re.search(rb'MWH_POLL_WRITE_PASS 3 1\r?\n', application)
    assert re.search(rb'MWH_POLL_EINTR_PASS 4 -4\r?\n', application)
    times = re.findall(rb'MWH_POLL_TIMEOUT_PASS (\d+) (\d+)\r?\n', application)
    assert len(times) == 1
    elapsed, empty = map(int, times[0])
    assert elapsed >= 80000000 and empty >= 40000000
    observed = {}
    for event, expected in [('PARKED', [1, 1, 2, 3, 4]), ('WAKE', [2, 3]), ('INTERRUPT', [4])]:
        tids = [int(x) for x in re.findall(b'MWH_POLL_' + event.encode() + rb' (\d+)\r?\n', reply)]
        assert tids == expected, (event, tids)
        observed[event.lower()] = tids
    order = re.findall(rb'MWH_POLL_(PARKED|WAKE|INTERRUPT) (\d+)\r?\n', reply)
    assert order == [(b'PARKED', b'1'), (b'PARKED', b'1'), (b'PARKED', b'2'), (b'WAKE', b'2'),
                     (b'PARKED', b'3'), (b'WAKE', b'3'), (b'PARKED', b'4'), (b'INTERRUPT', b'4')], order
    assert len(re.findall(rb'MWH_SYSCALL 7\r?\n', reply)) == 11
    results = syscall_results(reply)
    assert results[7] == [3, 4, 3, 2, 0, 0], results[7]
    assert results[56] == [2, 3, 4] and results[290] == [3] * 4
    assert results[32] == [4, 6, 4, 4, 4]
    return {**frames, **observed, 'timeout_ns': elapsed, 'empty_timeout_ns': empty,
            'immediate_results': results[7]}


epoll_markers = tuple(b'MWH_EPOLL_' + name + b'_PASS' for name in (
    b'LEVEL', b'EDGE', b'ONESHOT', b'TIMEOUT', b'WAKE', b'REUSE', b'EINTR', b'RACE', b'PROBE'))


def epoll_evidence(reply):
    application = descriptor_text(reply, epoll_markers)
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10]
    assert b'MWH_SIGNAL_RESTART ' not in reply
    assert re.search(rb'MWH_EPOLL_WAKE_PASS 2 1\r?\n', application)
    assert re.search(rb'MWH_EPOLL_EINTR_PASS 3 -4\r?\n', application)
    winner, loser = map(int, re.search(rb'MWH_EPOLL_RACE_PASS (\d+) (\d+)\r?\n', application).groups())
    assert {winner, loser} == {4, 5}
    times = re.findall(rb'MWH_EPOLL_TIMEOUT_PASS (\d+)\r?\n', application)
    assert len(times) == 1 and int(times[0]) >= 80000000
    observed = {}
    for event, expected in [('WAKE', [2, winner, loser]), ('INTERRUPT', [3])]:
        tids = [int(x) for x in re.findall(b'MWH_EPOLL_' + event.encode() + rb' (\d+)\r?\n', reply)]
        assert tids == expected, (event, tids)
        observed[event.lower()] = tids
    parks = [int(x) for x in re.findall(rb'MWH_EPOLL_PARKED (\d+)\r?\n', reply)]
    assert parks[:3] == [1, 2, 3] and sorted(parks[3:5]) == [4, 5] and parks[5:] == [loser], parks
    order = re.findall(rb'MWH_EPOLL_(PARKED|WAKE|INTERRUPT) \d+\r?\n', reply)
    assert order == [b'PARKED', b'PARKED', b'WAKE', b'PARKED', b'INTERRUPT',
                     b'PARKED', b'PARKED', b'WAKE', b'PARKED', b'WAKE'], order
    observed['parked'] = parks
    results = syscall_results(reply)
    assert len(re.findall(rb'MWH_SYSCALL 232\r?\n', reply)) == 25
    assert results[213] == [-22, 3] and results[291] == [-22, 3]
    assert results[290] == [4, 5, 4, 4, 4] and results[56] == [2, 3, 4, 5]
    assert results[233] == [-2, -2, 0, -17] + [0] * 11 + [-2, 0, 0, 0, 0], results[233]
    assert results[232] == [1, 1, 2, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0, 2, 0, 1], results[232]
    assert results[7] == [0, 1, 1, 0, 0, 0], results[7]
    return {**frames, **observed, 'timeout_ns': int(times[0]), 'control_results': results[233],
            'immediate_results': results[232], 'poll_results': results[7]}


socket_markers = tuple(b'MWH_SOCKET_' + name + b'_PASS' for name in (
    b'STREAM', b'READY', b'SHUTDOWN', b'READ', b'EINTR', b'RESTART', b'PROBE'))


def socket_workers(application):
    # Linux assigns its own TIDs. Both runs must print exactly the same trials
    # and return values, in order, with no extra fields or duplicate lines.
    lines = [line for line in application.splitlines() if b'MWH_SOCKET_' in line]
    assert len(lines) == len(socket_markers), lines
    assert tuple(lines[:3]) == socket_markers[:3] and lines[-1] == socket_markers[-1], lines
    workers = []
    for marker, result, line in zip(socket_markers[3:6], (4, -4, 4), lines[3:6]):
        match = re.fullmatch(marker + rb' ([1-9]\d*) ' + str(result).encode(), line)
        assert match, (marker, result, line)
        workers.append(int(match[1]))
    return workers


def descriptor_stdout(body, output_bytes):
    # Buffered markers flush after the last close. Check each actual
    # short write without assuming where libc split the application lines.
    tail = re.split(rb'MWH_SYSCALL 3\r?\n', body)[-1]
    chunks = re.findall(rb'MWH_SYSCALL 1\r?\n(.*?)MWH_RESULT (\d+)\r?\n', tail, re.S)
    sizes = [int(size) for _, size in chunks]
    assert sum(sizes) == output_bytes and all(sizes), sizes
    for data, size in chunks:
        assert len(data.replace(b'\r\n', b'\n')) == int(size), (data, size)
    return sizes


def socket_evidence(reply):
    application = descriptor_text(reply, socket_markers)
    workers = socket_workers(application)
    assert workers == [2, 3, 4], workers
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [13, 10, 10], frames
    observed = {}
    for event, expected_tids in [('SOCKET_PARK', [2, 3, 4, 4]), ('SOCKET_WAKE', [2, 4]),
                                 ('SOCKET_INTERRUPT', [3, 4]), ('SIGNAL_RESTART', [4])]:
        tids = [int(x) for x in re.findall(b'MWH_' + event.encode() + rb' (\d+)\r?\n', reply)]
        assert tids == expected_tids, (event, tids)
        observed[event.lower()] = tids
    body = reply[syscall_start(reply, 53):]
    results = syscall_results(body)
    output_bytes = sum(len(line) + 1 for line in application.splitlines() if line.startswith(b'MWH_SOCKET_'))
    stdout = descriptor_stdout(body, output_bytes)
    expected = {
        53: [0] * 4, 32: [5], 72: [1, 1, 0, 2050, 0, 2, 2050, 2], 3: [0] * 11,
        44: [4, -32], 45: [-11, 3, 4, 1], 48: [0], 290: [3], 291: [6],
        7: [0, 2, 0, 1], 233: [0, 0], 232: [0, 2, 1, 0], 56: workers, 234: [0, 0],
        0: [-11, 2, 2, 8, 3, 4, 0], 1: [4, 3, 8, 4, 1, -32, 4, 4, *stdout],
    }
    for number, values in expected.items():
        assert results.get(number) == values, (number, results.get(number))
    assert len(re.findall(rb'MWH_SYSCALL 0\r?\n', body)) == 11

    # Follow the broker's serialized input and replies across sibling syscalls.
    # Keep the inline result of each trigger and the absence of one on parks.
    # Ignore scheduling traces and unrelated libc bookkeeping between them.
    tracked = False
    order = []
    for line in re.split(rb'\r?\n|(?=MWH_RESULT )', body[syscall_start(body, 48):]):
        if line.startswith(b'MWH_SYSCALL '):
            tracked = line.removeprefix(b'MWH_SYSCALL ') in (b'0', b'1', b'15', b'44', b'45', b'53', b'56', b'234')
        if line.startswith((b'MWH_SYSCALL ', b'MWH_RESULT ')):
            if tracked:
                order.append(line[4:])
        elif line.startswith((b'MWH_SOCKET_PARK ', b'MWH_SOCKET_INTERRUPT ', b'MWH_SOCKET_WAKE ',
                              b'MWH_SIGNAL_RESTART ', b'MWH_SIGNAL_DELIVER ', b'MWH_SIGNAL_RETURN ')):
            order.append(line[4:])
    assert order == [
        b'SYSCALL 0', b'RESULT 4', b'SYSCALL 0', b'RESULT 0', b'SYSCALL 1', b'RESULT 1',
        b'SYSCALL 45', b'RESULT 1', b'SYSCALL 44', b'RESULT -32', b'SYSCALL 1', b'RESULT -32',
        b'SIGNAL_DELIVER 13', b'SYSCALL 15', b'SIGNAL_RETURN 13',
        b'SYSCALL 53', b'RESULT 0', b'SYSCALL 56', b'RESULT 2', b'SYSCALL 0', b'SOCKET_PARK 2',
        b'SYSCALL 1', b'RESULT 4', b'SOCKET_WAKE 2',
        b'SYSCALL 53', b'RESULT 0', b'SYSCALL 56', b'RESULT 3', b'SYSCALL 0', b'SOCKET_PARK 3',
        b'SYSCALL 234', b'RESULT 0', b'SIGNAL_DELIVER 10', b'SOCKET_INTERRUPT 3',
        b'SYSCALL 15', b'SIGNAL_RETURN 10',
        b'SYSCALL 53', b'RESULT 0', b'SYSCALL 56', b'RESULT 4', b'SYSCALL 0', b'SOCKET_PARK 4',
        b'SYSCALL 234', b'RESULT 0', b'SIGNAL_RESTART 4', b'SIGNAL_DELIVER 10', b'SOCKET_INTERRUPT 4',
        b'SYSCALL 15', b'SIGNAL_RETURN 10', b'SYSCALL 0', b'SOCKET_PARK 4',
        b'SYSCALL 1', b'RESULT 4', b'SOCKET_WAKE 4',
    ] + [event for size in stdout for event in (b'SYSCALL 1', f'RESULT {size}'.encode())], order
    return {**frames, **observed, 'worker_tids': workers, 'order': [event.decode() for event in order],
            'syscall_results': {number: results[number] for number in expected}}


rights_markers = tuple(b'MWH_RIGHTS_' + name + b'_PASS' for name in (
    b'PEER', b'PEEK', b'SHARED', b'BATCH', b'DISCARD', b'WAIT', b'PROBE'))


def rights_output(application):
    lines = [line for line in application.splitlines() if b'MWH_RIGHTS_' in line]
    assert len(lines) == len(rights_markers), lines
    peer = re.fullmatch(rb'MWH_RIGHTS_PEER_PASS ([1-9]\d*) (\d+) (\d+)', lines[0])
    assert peer and tuple(lines[1:4]) == rights_markers[1:4], lines
    assert lines[4] == b'MWH_RIGHTS_DISCARD_PASS 36' and lines[6] == rights_markers[-1], lines
    worker = re.fullmatch(rb'MWH_RIGHTS_WAIT_PASS ([1-9]\d*) 4', lines[5])
    assert worker and worker[1] != peer[1], lines
    return {'peer': list(map(int, peer.groups())), 'worker_tid': int(worker[1]),
            'discarded_batches': 36, 'output_bytes': sum(len(line) + 1 for line in lines)}


def rights_evidence(reply):
    observed = rights_output(descriptor_text(reply, rights_markers))
    assert observed['peer'] == [1, 1000, 1000] and observed['worker_tid'] == 2, observed
    body = reply[syscall_start(reply, 53):]
    results = syscall_results(body)
    stdout = descriptor_stdout(body, observed['output_bytes'])
    expected = {
        53: [0], 55: [0], 102: [1000], 104: [1000], 257: [5], 32: [7, 8, 5],
        290: [6, 5, 6] + [5] * 11, 72: [1, 1, 0, 0] + [1] * 9, 8: [2, 4], 7: [0, 3, 0],
        46: [-9, 6] + [8] * 37 + [4], 47: [-11, 3, 4, 2, -11] + [8] * 19 + [-11],
        0: [1] * 4 + [8] * 23, 1: [8, 8, *stdout], 3: [0] * 33, 56: [2],
    }
    for number, values in expected.items():
        assert results.get(number) == values, (number, results.get(number))
    assert syscall_results(body[:syscall_start(body, 257)])[39] == [1]

    # Keep the closes before slot reuse and the order of all four queued
    # batches in each round. Plain reads alternate with truncated receives.
    worker = syscall_start(body, 56)
    calls = [int(value) for value in re.findall(rb'MWH_SYSCALL (0|3|46|47|290)\r?\n', body[:worker])]
    shared = [290, 0, 46, 47, 46, 3, 3, 290, 290, 47, 0, 47, 47, 47] + [0] * 5 + [3] * 8
    batch = [290, 46, 3, 47, 0] + [3] * 8
    discard = [290, 46, 46, 46, 46, 3, 0, 47, 0, 47]
    assert calls == shared + batch + discard * 9 + [47, 3, 290], calls

    # The worker may receive its reference before or after the sender closes
    # the original. Both operations must finish before the final eventfd read.
    assert re.findall(rb'MWH_SOCKET_([^\r\n]*)', reply) == [b'PARK 2', b'WAKE 2']
    assert b'MWH_SIGNAL_' not in reply
    tail = body[worker:]
    order = re.findall(rb'^MWH_(SYSCALL (?:0|1|46|47|56|60|72|231)|SOCKET_\w+ \d+|TARGET_\w+ \d+)\r?$',
                       tail, re.M)
    assert order == [b'SYSCALL 56', b'SYSCALL 47', b'SOCKET_PARK 2', b'SYSCALL 46', b'SOCKET_WAKE 2',
                     b'SYSCALL 72', b'SYSCALL 60', b'SYSCALL 0', *([b'SYSCALL 1'] * len(stdout)), b'SYSCALL 231',
                     b'TARGET_OUTCOME 1', b'TARGET_CODE 0'], order
    before_wake = syscall_results(tail.split(b'MWH_SOCKET_WAKE 2', 1)[0])
    assert before_wake.get(46) == [4] and 47 not in before_wake, before_wake
    assert syscall_start(tail, 46) < syscall_start(tail, 3) < syscall_start(tail, 0)
    assert syscall_results(tail[syscall_start(tail, 0):])[3] == [0, 0, 0]
    return {**observed, 'order': [event.decode() for event in order],
            'syscall_results': {number: results[number] for number in expected}}


seqpacket_markers = tuple(b'MWH_SEQPACKET_' + name + b'_PASS' for name in (
    b'RECORD', b'TRUNC', b'RIGHTS', b'ZERO', b'WAIT', b'EOF', b'PROBE'))


def seqpacket_output(application):
    lines = [line for line in application.splitlines() if b'MWH_SEQPACKET_' in line]
    assert len(lines) == len(seqpacket_markers), lines
    assert tuple(lines[:4]) == seqpacket_markers[:4] and tuple(lines[5:]) == seqpacket_markers[5:], lines
    worker = re.fullmatch(rb'MWH_SEQPACKET_WAIT_PASS ([1-9]\d*) 4', lines[4])
    assert worker, lines
    return {'worker_tid': int(worker[1]), 'output_bytes': sum(len(line) + 1 for line in lines)}


def seqpacket_evidence(reply):
    observed = seqpacket_output(descriptor_text(reply, seqpacket_markers))
    assert observed['worker_tid'] == 2, observed
    body = reply[syscall_start(reply, 53):]
    results = syscall_results(body)
    stdout = descriptor_stdout(body, observed['output_bytes'])
    expected = {
        53: [0], 44: [0, 4], 45: [-11, 2, 5, -11, -11, 0, 0, -11] + [0, -11] * 2 + [-11, 4, 0],
        46: [6], 47: [3, 6, 4], 48: [0], 72: [1, 0], 290: [5, 5, 5], 291: [6],
        7: [0, 2, 1, 0] + [1, 1, 0] * 2, 233: [0, 0], 232: [0, 2, 1, 0], 56: [2], 3: [0] * 8,
        0: [3, 8, 8, 8, 0, 0, 0], 1: [2, 5, 4, 8, 8, 0, 1, 4, *stdout],
    }
    for number, values in expected.items():
        assert results.get(number) == values, (number, results.get(number))

    # Distinguish separate records, the peeked attachment and its successor,
    # and the queued empty packet followed by EAGAIN while the peer is open.
    calls = [int(value) for value in re.findall(rb'MWH_SYSCALL (\d+)\r?\n', body) if int(value) in expected]
    records = [53, 45, 1, 1, 45, 45, 0, 45]
    rights = [290, 46, 3, 290, 1, 47, 72, 47, 72, 1, 0, 0, 47, 45, 3, 3, 3]
    zero = [290, 291, 233, 233, 7, 232, 44, 1, 7, 232, 0, 45, 7, 232, 45, 45, 7, 232, 3, 3]
    zero += [1, 7, 0, 7, 45, 7, 45] * 2
    assert calls == records + rights + zero + [56, 0, 1, 45, 44, 48, 45, 0, 45, 3, 3] + [1] * len(stdout), calls

    # The read must park before the only wakeup write. After the worker exits,
    # drain a packet queued before SHUT_WR, then observe EOF twice.
    assert re.findall(rb'MWH_SOCKET_([^\r\n]*)', reply) == [b'PARK 2', b'WAKE 2']
    assert b'MWH_SIGNAL_' not in reply
    tail = body[syscall_start(body, 56):]
    order = re.findall(rb'^MWH_(SYSCALL (?:0|1|3|44|45|48|56|60|231)|SOCKET_\w+ \d+|TARGET_\w+ \d+)\r?$',
                       tail, re.M)
    assert order == [b'SYSCALL 56', b'SYSCALL 0', b'SOCKET_PARK 2', b'SYSCALL 1', b'SOCKET_WAKE 2',
                     b'SYSCALL 60', b'SYSCALL 45', b'SYSCALL 44', b'SYSCALL 48', b'SYSCALL 45',
                     b'SYSCALL 0', b'SYSCALL 45', b'SYSCALL 3', b'SYSCALL 3', *([b'SYSCALL 1'] * len(stdout)),
                     b'SYSCALL 231', b'TARGET_OUTCOME 1', b'TARGET_CODE 0'], order
    before_wake = syscall_results(tail.split(b'MWH_SOCKET_WAKE 2', 1)[0])
    assert 0 not in before_wake and before_wake.get(1) == [4], before_wake
    return {**observed, 'order': [event.decode() for event in order],
            'syscall_results': {number: results[number] for number in expected}}


pwait_markers = tuple(b'MWH_PWAIT_' + name + b'_PASS' for name in (
    b'ARGS', b'READY', b'TIMEOUT', b'PENDING', b'WAKE', b'EINTR', b'RESTORE', b'PROBE'))


def pwait_output(application):
    lines = [line for line in application.splitlines() if b'MWH_PWAIT_' in line]
    assert len(lines) == len(pwait_markers), lines
    assert tuple(lines[:2]) == pwait_markers[:2] and lines[3] == pwait_markers[3] and lines[-1] == pwait_markers[-1]
    elapsed = re.fullmatch(pwait_markers[2] + rb' (\d+) (\d+)', lines[2])
    assert elapsed and min(map(int, elapsed.groups())) >= 40000000, lines[2]
    workers = []
    for marker, result, line in zip(pwait_markers[4:7], (b'1 0', b'-4 1', b'0 1'), lines[4:7]):
        worker = re.fullmatch(marker + rb' ([1-9]\d*) ' + result, line)
        assert worker, line
        workers.append(int(worker[1]))
    return {'worker_tids': workers, 'ppoll_ns': int(elapsed[1]), 'epoll_pwait2_ns': int(elapsed[2]),
            'output_bytes': sum(len(line) + 1 for line in lines)}


def pwait_evidence(reply):
    observed = pwait_output(descriptor_text(reply, pwait_markers))
    assert observed['worker_tids'] == [2, 3, 4], observed
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [10] * 4, frames
    body = reply[syscall_start(reply, 290):]
    stdout = descriptor_stdout(body, observed['output_bytes'])

    # Keep each mask size and inline result with the syscall that produced
    # it. Parked calls resume through the broker and have no inline result.
    order = []
    tracked = False
    events = rb'SYSCALL|RESULT|PWAIT_SIGSETSIZE|PWAIT_TIMEOUT|(?:E?POLL|SIGNAL|TARGET)_[A-Z_]+'
    for event, raw in re.findall(rb'MWH_(' + events + rb') (-?\d+)\r?\n', body):
        value = int(raw)
        if event == b'SYSCALL':
            tracked = value in (0, 1, 3, 7, 15, 56, 60, 62, 231, 232, 233, 234, 271, 281, 290, 291, 441)
        if tracked or event not in (b'SYSCALL', b'RESULT'):
            order.append((event.decode(), value))

    def call(number, result=None, mask_size=None):
        items = [('SYSCALL', number)]
        if mask_size is not None:
            items.append(('PWAIT_SIGSETSIZE', mask_size))
        if result is not None:
            items.append(('RESULT', result))
        return items

    deliver = ('SIGNAL_DELIVER', 10)
    resume = [*call(15), ('SIGNAL_RETURN', 10)]
    assert order == [
        *call(290, 3), *call(291, 4), *call(233, 0),
        *call(271, -22, 16), *call(281, -22, 16), *call(441, -22, 16), *call(271, -22, 8), *call(441, -22, 8),
        *call(271, 1), *call(281, 1, 8), *call(441, 1, 8), *call(0, 8),
        *call(271, None, 8), ('POLL_PARKED', 1), ('PWAIT_TIMEOUT', 1),
        *call(441, None, 8), ('EPOLL_PARKED', 1), ('PWAIT_TIMEOUT', 1),
        *call(234, 0), *call(271, -4, 8), deliver, *resume,
        *call(62, 0), *call(281, -4, 8), deliver, *resume,
        *call(56, 2), *call(271, None, 8), ('POLL_PARKED', 2), *call(1, 8), ('POLL_WAKE', 2), *call(60), *call(0, 8),
        *call(56, 3), *call(441, None, 8), ('EPOLL_PARKED', 3), *call(234, 0),
        deliver, ('EPOLL_INTERRUPT', 3), *resume, *call(60),
        *call(56, 4), *call(281, None, 8), ('EPOLL_PARKED', 4), *call(234, 0),
        deliver, ('PWAIT_TIMEOUT', 4), *resume, *call(60), *call(3, 0), *call(3, 0),
        *(item for size in stdout for item in call(1, size)),
        *call(231), ('TARGET_OUTCOME', 1), ('TARGET_CODE', 0),
    ], order
    return {**observed, **frames, 'order': order}


memfd_markers = tuple(b'MWH_MEMFD_' + name + b'_PASS' for name in (
    b'FLAGS', b'IO', b'RIGHTS', b'SHARED', b'SEALS', b'REUSE', b'PROBE'))


def memfd_output(application):
    lines = [line for line in application.splitlines() if b'MWH_MEMFD_' in line]
    expected = list(memfd_markers)
    expected[5] += b' 40'
    assert lines == expected, lines
    return {'reuse_rounds': 40, 'output_bytes': sum(len(line) + 1 for line in lines)}


def memfd_evidence(reply):
    application = descriptor_text(reply, memfd_markers)
    observed = memfd_output(application)
    body = reply[syscall_start(reply, 319):]
    calls = re.split(rb'MWH_SYSCALL (\d+)\r?\n', body)
    assert calls[-2] == b'231' and b'MWH_RESULT ' not in calls[-1]
    assert body.count(b'MWH_TARGET_') == 2
    assert re.findall(rb'MWH_TARGET_([^\r\n]+)', calls[-1]) == [b'OUTCOME 1', b'CODE 0']
    order, addresses, private, stdout = [], [], [], bytearray()
    # Each successful shared mmap/munmap has its own offset diagnostic
    # before the result. The refused mapping must have none.
    for number, block in zip(calls[1:-2:2], calls[2:-2:2]):
        n = int(number)
        match = re.search(rb'MWH_RESULT (-?\d+)\r?\n', block)
        assert match and block.count(b'MWH_RESULT ') == 1, (n, block)
        result = int(match[1])
        payload = block[:match.start()]
        if n == 1 and payload:
            # libc may write a partial marker or flush several at once.
            data = payload.replace(b'\r\n', b'\n')
            assert len(data) == result, (data, result)
            stdout.extend(data)
            continue
        if n in (12, 318):  # libc output buffer setup
            continue
        if n in (5, 262):
            if (32, 4) not in order:  # stdout before the fixture's dup
                assert result == 0
                continue
            n = 5  # glibc may use newfstatat with AT_EMPTY_PATH
        offsets = re.findall(rb'MWH_MEMFD_(SHARE|UNMAP) (\d+)\r?\n', payload)
        if n == 9:
            flags = re.findall(rb'MWH_MMAP_FLAGS (\d+)\r?\n', payload)
            assert flags in ([b'1'], [b'2']), block
            if flags == [b'2']:
                assert not offsets and 0x48000000 <= result <= 0x50000000 - 8192 and result % 4096 == 0
                assert all(not result <= other < result + 8192 for other in addresses)
                private.append(result)
                order.append((9, 0))
                continue
            if result >= 0:
                assert 0x48000000 <= result < 0x50000000 and result % 4096 == 0, result
                addresses.append(result)
                result = 0
        if offsets:
            assert not result and len(offsets) == 1 and (n, offsets[0][0]) in ((9, b'SHARE'), (11, b'UNMAP')), block
            order.append((n, result, int(offsets[0][1])))
        else:
            order.append((n, result))
    assert len(stdout) == observed['output_bytes'] and memfd_output(bytes(stdout)) == observed
    assert len(private) == 1 and len(set(addresses[:3])) == 3 and len(addresses) == 3 + observed['reuse_rounds']
    for event in (b'SHARE', b'UNMAP'):
        offsets = re.findall(b'MWH_MEMFD_' + event + rb' (\d+)\r?\n', reply)
        assert offsets == [b'1'] * 3 + [b'0'] * observed['reuse_rounds'], offsets
    flags = [(319, -22)] * 2
    for cloexec in (0, 1):
        flags += [(319, 3), (72, cloexec), (72, 32770), (72, 1), (72, -1), (3, 0)]
    io = [(319, 3), (72, 0), (32, 4), (72, 0), (72, 0), (72, -22), (20, 4), (8, 4),
          (18, 2), (17, 4), (8, 4), (5, 0), (8, 0), (19, 4), (8, 4), (77, 0), (17, 0), (77, 0),
          (17, 8), (17, 2), (8, 4), (3, 0), (5, 0), (7, 1), (291, 4), (233, -1), (232, 0), (3, 0)]
    rights = [(53, 0), (46, 1), (3, 0), (319, 3), (1, 1), (47, 1), (72, 1),
              (8, 4), (17, 1), (17, 1)] + [(3, 0)] * 3
    shared = [(9, 0, 1)] * 2 + [(17, 1), (17, 1), (18, 1)] + [(10, 0)] * 3
    shared += [(9, 0), (17, 2), (11, 0)]
    seals = [(72, 0), (72, 22), (77, -1), (77, -1), (18, -1), (9, -1), (9, 0, 1), (10, -13),
             (11, 0, 1), (10, 0), (72, -16), (72, 22), (10, 0), (11, 0, 1), (72, 0),
             (72, 31), (3, 0), (11, 0, 1)]
    reuse = [(319, 3), (72, 1), (72, 0), (77, 0), (9, 0, 0), (3, 0), (11, 0, 0)]
    assert order == flags + io + rights + shared + seals + reuse * observed['reuse_rounds'], order
    return {**observed, 'shared_addresses': addresses, 'private_address': private[0], 'order': order}


pressure_case = '/bin/memfd_probe pressure'
pressure_markers = (b'MWH_MEMFD_PRESSURE_FULL_PASS', b'MWH_MEMFD_PRESSURE_ROLLBACK_PASS',
                    b'MWH_MEMFD_PRESSURE_RECOVER_PASS', b'MWH_MEMFD_PRESSURE_PASS')


def memfd_pressure_evidence(reply):
    application = descriptor_text(reply, pressure_markers)
    lines = [line for line in application.splitlines() if b'MWH_MEMFD_' in line]
    assert len(lines) == 4 and tuple(lines[1:]) == pressure_markers[1:], lines
    full = re.fullmatch(pressure_markers[0] + rb' ([1-9]\d*)', lines[0])
    assert full and 3 < int(full[1]) <= 4096, lines[0]
    count = int(full[1])
    parts = re.split(rb'MWH_SYSCALL (\d+)\r?\n', reply[syscall_start(reply, 319):])
    calls = zip(parts[1::2], parts[2::2])

    def expect(number, result, *records):
        actual, block = next(calls, (None, b''))
        assert actual == str(number).encode(), (number, actual, block)
        found = re.findall(rb'MWH_[^\r\n]+', block)
        if number == 231:
            assert found == [b'MWH_TARGET_OUTCOME 1', b'MWH_TARGET_CODE 0'], found
            return
        assert found and found[:-1] == list(records), (number, records, found)
        returned = re.fullmatch(rb'MWH_RESULT (-?\d+)', found[-1])
        assert returned and (result is None or int(returned[1]) == result), (number, result, block)
        if number == 1:  # Each marker is one explicit short write.
            assert block.replace(b'\r\n', b'\n').startswith(records[0] + b'\n'), block
        return int(returned[1])

    expect(319, 3)
    expect(77, 0)
    shared, zero = b'MWH_MMAP_FLAGS 1', b'MWH_MEMFD_SHARE 0'
    base = expect(9, None, shared, zero, b'MWH_MEMFD_SHARE 1', b'MWH_MEMFD_SHARE 2')
    # Each successful non-fixed mmap leaves a one-page gap. The refusal
    # must occur while there is still space in the guest address window.
    next_alias = base + 4 * 4096
    assert base >= 0x48000000 and base % 4096 == 0 and next_alias + count * 8192 < 0x50000000, base
    for index in range(count):
        expect(9, next_alias + index * 8192, shared, zero)
    expect(9, -12, shared)
    expect(1, len(lines[0]) + 1, lines[0])
    expect(10, -12, b'MWH_PAGE_RESOURCE 8', b'MWH_PAGE_RETRY_RESULT -7')
    expect(11, -12, b'MWH_PAGE_RESOURCE 9', b'MWH_PAGE_RETRY_RESULT -7')
    expect(1, len(lines[1]) + 1, lines[1])
    for _ in range(3):
        expect(11, 0, b'MWH_MEMFD_UNMAP 0')
    expect(10, 0)
    expect(17, -14)  # copy into the now read-only middle page
    expect(10, 0)
    expect(11, 0, b'MWH_MEMFD_UNMAP 1')
    for _ in range(3):
        expect(17, 1)
    expect(3, 0)
    for line in lines[2:]:
        expect(1, len(line) + 1, line)
    expect(231, None)
    assert next(calls, None) is None
    return {'base_address': base, 'aliases': count, 'shared_pages': count + 3,
            'unmapped_pages': 4, 'views_at_exit': count - 1, 'output_bytes': sum(len(line) + 1 for line in lines)}


pipe_markers = tuple(b'MWH_PIPE_' + name + b'_PASS' for name in (
    b'FLAGS', b'READY', b'EOF', b'ATOMIC', b'SIGPIPE', b'READ', b'WRITE', b'EINTR', b'RESTART', b'PROBE'))


def pipe_output(application):
    lines = [line for line in application.splitlines() if b'MWH_PIPE_' in line]
    assert len(lines) == len(pipe_markers) and tuple(lines[:3]) == pipe_markers[:3], lines
    assert lines[4] == pipe_markers[4] and lines[-1] == pipe_markers[-1], lines
    capacity = re.fullmatch(pipe_markers[3] + rb' ([1-9]\d*)', lines[3])
    assert capacity and int(capacity[1]) % 4096 == 0, lines[3]
    workers = []
    for marker, result, line in zip(pipe_markers[5:9], (4, 4096, -4, 4), lines[5:9]):
        worker = re.fullmatch(marker + rb' ([1-9]\d*) ' + str(result).encode(), line)
        assert worker, line
        workers.append(int(worker[1]))
    return {'capacity': int(capacity[1]), 'worker_tids': workers, 'output_bytes': sum(len(line) + 1 for line in lines)}


def collect_stdout_write(number, result, block, stdout):
    if number != 1 or not result or result < 0:
        return False
    # A data write waking a parked peer can emit a capture trace before
    # its result. Only whole trace lines qualify as a non-output write.
    payload = block.split(b'MWH_RESULT ', 1)[0]
    if re.fullmatch(rb'(?:' + interrupt_capture + rb')*', payload):
        return False
    chunk = payload.replace(b'\r\n', b'\n')
    assert len(chunk) == result, (result, chunk)
    stdout.extend(chunk)
    return True


def pipe_evidence(reply):
    observed = pipe_output(descriptor_text(reply, pipe_markers))
    assert observed['capacity'] == 4096 and observed['worker_tids'] == [2, 3, 4, 5], observed
    frames = signal_evidence(reply)
    assert frames['delivered'] == frames['returned'] == [13, 10, 10], frames
    calls = re.split(rb'MWH_SYSCALL (\d+)\r?\n', reply[syscall_start(reply, 293):])
    order, stdout = [], bytearray()
    # Keep parks distinct from an inline result. A wake or signal may arrive
    # between unrelated runtime calls from the thread that triggered it.
    for number, block in zip(calls[1::2], calls[2::2]):
        n = int(number)
        events = [(name.decode(), int(value)) for name, value in re.findall(
            rb'MWH_(RESULT|PIPE_PARK|PIPE_WAKE|PIPE_INTERRUPT|SIGNAL_\w+|TARGET_\w+) (-?\d+)\r?\n', block)]
        result = events.pop(0)[1] if events and events[0][0] == 'RESULT' else None
        if n in (0, 1, 3, 7, 8, 15, 16, 19, 20, 22, 32, 56, 60, 72, 231, 232, 233, 234, 291, 293) \
                and not collect_stdout_write(n, result, block, stdout):
            order.append((n, result))
        order.extend(events)
    assert len(stdout) == observed['output_bytes'] and pipe_output(bytes(stdout)) == observed
    close_pair = [(3, 0), (3, 0)]
    flags = [(293, -22), (293, 0), (32, 5), (32, 6), (72, 1), (72, 1), (72, 0), (72, 0),
             (72, 2048), (72, 2049), (72, 0), (72, 1), (72, 2048), (72, 0), (72, 2049),
             (0, -9), (1, -9), (8, -29), (0, -11), (3, 0)]
    ready = [(291, 3), (233, 0), (7, 0), (232, 0), (20, 5), (16, 0), (7, 1), (232, 1),
             (19, 5), (16, 0), (7, 0), (232, 0)]
    eof = [(3, 0), (7, 0), (232, 0), (1, 4), (3, 0), (7, 1), (232, 1), (0, 4),
           (7, 1), (232, 1), (0, 0), *close_pair]
    atomic = [(293, 0), (72, 4096), (7, 1), (1, 4095), (20, -11), (16, 0), (1, 1), (16, 0),
              (7, 0), (1, -11), (0, 4095), (0, 1), (16, 0), *close_pair]
    broken = [(22, 0), (3, 0), (7, 1), (1, 0), (1, -32), ('SIGNAL_DELIVER', 13),
              (15, None), ('SIGNAL_RETURN', 13), (3, 0)]
    read = [(22, 0), (56, 2), (19, None), ('PIPE_PARK', 2), (20, 4), ('PIPE_WAKE', 2), (60, None), *close_pair]
    write = [(22, 0), (72, 4096), (1, 4096), (16, 0), (56, 3), (20, None), ('PIPE_PARK', 3),
             (0, 4096), ('PIPE_WAKE', 3), (60, None), (16, 0), (0, 4096), *close_pair]
    signals = []
    for tid in (4, 5):
        signals += [(22, 0), (56, tid), (0, None), ('PIPE_PARK', tid), (234, 0)]
        if tid == 5:
            signals.append(('SIGNAL_RESTART', tid))
        signals += [('SIGNAL_DELIVER', 10), ('PIPE_INTERRUPT', tid), (15, None), ('SIGNAL_RETURN', 10)]
        if tid == 5:
            signals += [(0, None), ('PIPE_PARK', tid), (1, 4), ('PIPE_WAKE', tid)]
        signals += [(60, None), *close_pair]
    exit_group = [(231, None), ('TARGET_OUTCOME', 1), ('TARGET_CODE', 0)]
    assert order == flags + ready + eof + atomic + broken + read + write + signals + exit_group, order
    return {**observed, **frames, 'order': order}


ipc_mix_markers = tuple(b'MWH_IPC_MIX_' + name + b'_PASS' for name in (
    b'RIGHTS', b'SHARED', b'EPOLL', b'EOF', b'PROBE'))
ipc_mix_stdout = b'\n'.join(ipc_mix_markers) + b'\n'


def ipc_mix_evidence(reply):
    application = descriptor_text(reply, ipc_mix_markers)
    assert tuple(line for line in application.splitlines() if b'MWH_IPC_MIX_' in line) == ipc_mix_markers
    calls = re.split(rb'MWH_SYSCALL (\d+)\r?\n', reply[syscall_start(reply, 53):])
    order, addresses, stdout = [], [], bytearray()
    for number, block in zip(calls[1::2], calls[2::2]):
        n = int(number)
        events = [(name.decode(), int(value)) for name, value in re.findall(
            rb'MWH_(RESULT|MMAP_FLAGS|(?:MEMFD|SOCKET|EPOLL|PIPE|EVENTFD|POLL|SIGNAL|TARGET)_\w+) (-?\d+)\r?\n',
            block)]
        if n == 9:
            assert events and events[0][0] == 'MMAP_FLAGS', block
            flags = events.pop(0)[1]
            if flags & 0x23 == 0x22:  # pthread's private anonymous stack
                assert len(events) == 1 and events[0][0] == 'RESULT' and events[0][1] > 0, block
                continue
            assert flags == 1 and events and events[0] == ('MEMFD_SHARE', 0), block
            events.pop(0)
        if n == 11:
            assert events and events[0] == ('MEMFD_UNMAP', 0), block
            events.pop(0)
        result = events.pop(0)[1] if events and events[0][0] == 'RESULT' else None
        if n == 9:
            assert result and 0x48000000 <= result < 0x50000000 and result % 4096 == 0, block
            assert result not in addresses, addresses
            addresses.append(result)
            result = 0
        # Runtime clock reads and the scheduling-dependent join futex may
        # interleave. Keep every descriptor call and every completion edge.
        if n in (0, 1, 3, 9, 11, 32, 46, 47, 53, 56, 60, 72, 77, 231, 232, 233, 290, 291, 293, 319) \
                and not collect_stdout_write(n, result, block, stdout):
            order.append((n, result))
        order.extend(events)
    assert stdout == ipc_mix_stdout, stdout
    close = (3, 0)
    setup = [(53, 0), (319, 5), (290, 6), (293, 0), (32, 9), (77, 0), (9, 0), (56, 2)]
    rights = [(47, None), ('SOCKET_PARK', 2), (46, 1), ('SOCKET_WAKE', 2)] + [(72, 1)] * 3
    reuse = [close] * 3 + [(290, 5), (32, 6), (32, 7), (9, 0), close, (291, 10), (233, 0), (233, 0)]
    wait = [(232, None), ('EPOLL_PARKED', 2)]
    wake = ('EPOLL_WAKE', 2)
    counter = wait + [(1, 8), wake, (1, 8), (232, 0), (233, 0), (232, 1), (0, 8)]
    data = wait + [(1, 3), wake, (0, 3), (233, 0)]
    eof = wait + [close, wake, (0, 0), close, close, close, (11, 0), (60, None)]
    finish = [(0, 8)] + [close] * 6 + [(11, 0), (231, None), ('TARGET_OUTCOME', 1), ('TARGET_CODE', 0)]
    assert order == setup + rights + reuse + counter + data + eof + finish, order
    return {'output_bytes': len(stdout), 'shared_addresses': addresses, 'order': order}


def run_linux_control(loader, library, executable, output, markers, report, arguments=()):
    control = subprocess.run([str(loader), '--library-path', str(library), str(executable), *arguments],
                             capture_output=True, timeout=30, check=False)
    control_output = control.stdout + control.stderr
    output.write_bytes(control_output)
    report.update(status='failed', exit=control.returncode, output_sha256=sha(output),
                  elf_sha256=sha(executable), loader_sha256=sha(loader), libc_sha256=sha(library / 'libc.so.6'))
    assert control.returncode == 0, control_output[-8000:]
    assert all(marker in control_output for marker in markers), control_output[-8000:]
    if markers == socket_markers:
        report['worker_tids'] = socket_workers(control_output)
    if markers == rights_markers:
        report.update(rights_output(control_output))
    if markers == seqpacket_markers:
        report.update(seqpacket_output(control_output))
    if markers == pwait_markers:
        report.update(pwait_output(control_output))
    if markers == memfd_markers:
        report.update(memfd_output(control_output))
    if markers == pipe_markers:
        report.update(pipe_output(control_output))
    if markers == ipc_mix_markers:
        assert control.stdout == ipc_mix_stdout and not control.stderr, control_output
        report['output_bytes'] = len(control.stdout)
    report['status'] = 'passed'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--inputs', type=Path, required=True, help='directory containing rootfs/')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    parser.add_argument('--thread-inputs', type=Path, help='verified official headers/CRT prepared by prepare_mwh_thread_inputs.py')
    parser.add_argument('--signals', action='store_true', help='include the glibc signal handler fixture')
    parser.add_argument('--async-signals', action='store_true', help='include the running and parked pthread signal fixture')
    parser.add_argument('--thread-capacity', action='store_true',
                        help='exercise the 128-thread application budget, interrupted waits, refusal and reuse')
    parser.add_argument('--linux-control', action='store_true', help='run the exact fixture ELFs with the locked Linux loader/libc before guest qualification')
    parser.add_argument('--case', action='append', default=[],
                        help='only run the specified guest argument string, repeatable')
    args = parser.parse_args()
    if args.linux_control and not args.thread_inputs:
        parser.error('--linux-control requires --thread-inputs')
    if args.signals and not args.thread_inputs:
        parser.error('--signals requires --thread-inputs')
    if args.async_signals and not args.signals:
        parser.error('--async-signals requires --signals')
    if args.thread_capacity and not args.async_signals:
        parser.error('--thread-capacity requires --async-signals')
    system = args.system.resolve(strict=True)
    inputs = args.inputs.resolve(strict=True)
    out = args.output.absolute()
    out.mkdir(parents=True, exist_ok=False)
    probes = {}
    if args.thread_inputs:
        probes['fd'] = (fd_markers, fd_evidence)
    if args.async_signals:
        probes['eventfd'] = (eventfd_markers, eventfd_evidence)
        probes['poll'] = (poll_markers, poll_evidence)
        probes['epoll'] = (epoll_markers, epoll_evidence)
        probes['socket'] = (socket_markers, socket_evidence)
        probes['rights'] = (rights_markers, rights_evidence)
        probes['seqpacket'] = (seqpacket_markers, seqpacket_evidence)
        probes['pwait'] = (pwait_markers, pwait_evidence)
        probes['memfd'] = (memfd_markers, memfd_evidence)
        probes['pipe'] = (pipe_markers, pipe_evidence)
        probes['ipc_mix'] = (ipc_mix_markers, ipc_mix_evidence)
        probes['restart'] = (restart_markers, restart_evidence)
        probes['sleep'] = (sleep_markers, sleep_evidence)
        probes['suspend'] = (suspend_markers, suspend_evidence)
        probes['wake_op'] = (wake_op_markers, wake_op_evidence)
        probes['sigwait'] = (sigwait_markers, sigwait_evidence)
    if args.thread_capacity:
        probes['capacity'] = (capacity_markers, capacity_evidence)
    if args.signals:
        probes['altstack'] = (altstack_markers, altstack_evidence)
    probe_elfs = {name: out / f'{name}_fixture/{name}_probe.elf' for name in probes}
    report = {'status': 'failed', 'cpus': args.cpus, 'cases': [],
              'scope': 'single_thread_dynamic_linux_private_read_only_rootfs',
              'not_run': ['wechat', 'threads', 'signals', 'fork_exec', 'desktop', 'network']}
    guest = None
    try:
        identity = system_identity(system)
        report.update(identity)
        report['source_commit'] = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip()
        report['qemu_version'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        lock_path = root / 'tests/fixtures/mwh/dynamic_inputs.json'
        lock = json.loads(lock_path.read_text())
        report['input_lock_sha256'] = sha(lock_path)
        for name, entry in lock['files'].items():
            path = inputs / 'rootfs' / name
            assert path.stat().st_size == entry['bytes'] and sha(path) == entry['sha256'], name
        report['inputs'] = lock['files']
        binary = build(system, out / 'native')
        report['native_build'] = json.loads((out / 'native/build_receipt.json').read_text())
        fixture = root / 'tests/fixtures/mwh/dynamic_vm.S'
        report['vm_fixture_sha256'] = sha(fixture)
        subprocess.run(['x86_64-elf-as', '--64', str(fixture), '-o', str(out / 'dynamic_vm.o')], check=True)
        subprocess.run(['x86_64-elf-ld', '-pie', '--dynamic-linker', '/lib64/ld-linux-x86-64.so.2',
                        '-z', 'noexecstack', str(out / 'dynamic_vm.o'), '-o', str(out / 'dynamic_vm.elf')], check=True)
        report['vm_elf_sha256'] = sha(out / 'dynamic_vm.elf')
        thread_inputs = args.thread_inputs.resolve(strict=True) if args.thread_inputs else None
        if thread_inputs:
            report['scope'] = 'dynamic_linux_private_threads_and_normal_robust_exit'
            report['not_run'].remove('threads')
            report['not_run'] += ['signals_delivery', 'pthread_cancellation', 'process_shared_futex',
                                  'pi_futex', 'same_process_parallel_smp', 'wechat_thread_capacity']
            report['descriptor_probes'] = [name for name in probes
                                           if name in ('fd', 'eventfd', 'poll', 'epoll', 'socket', 'rights',
                                                       'seqpacket', 'pwait', 'memfd', 'pipe', 'ipc_mix')]
            report['thread_input_receipt_sha256'] = sha(thread_inputs / 'receipt.json')
            report['pthread_build'] = build_probe(thread_inputs, inputs, out / 'thread_fixture')
            signal_elf = out / 'signal_fixture/signal_probe.elf'
            if args.signals:
                report['scope'] = 'dynamic_linux_private_threads_robust_exit_signal_frames_and_altstack'
                report['signal_build'] = build_probe(thread_inputs, inputs, signal_elf.parent, fixture='signal_probe')
                report['not_run'].remove('signals')
                report['not_run'].remove('signals_delivery')
                report['not_run'] += ['asynchronous_signal_capture', 'parked_signal_interruption', 'realtime_signals']
                report['signal_linux_control'] = {'status': 'not_run', 'reason': '--linux-control not selected'}
                if args.async_signals:
                    report['scope'] = 'dynamic_linux_threads_signal_stacks_futex_restart_sleep_sigsuspend_and_wake_op'
                    report['not_run'].remove('asynchronous_signal_capture')
                    report['not_run'].remove('parked_signal_interruption')
                    if args.thread_capacity:
                        report['scope'] = 'dynamic_linux_threads_signals_and_tree_capacity'
                        report['capacity_profile'] = {'workers': 125, 'stack_bytes': 65536, 'guard_bytes': 4096,
                                                      'shared_address_space_parallel_cpus': 1}
                    report['async_signal_linux_control'] = {'status': 'not_run', 'reason': '--linux-control not selected'}
            for name, elf in probe_elfs.items():
                report[name + '_build'] = build_probe(thread_inputs, inputs, elf.parent, fixture=name + '_probe')
                report[name + '_linux_control'] = {'status': 'not_run', 'reason': '--linux-control not selected'}
            report['linux_control'] = {'status': 'not_run', 'reason': '--linux-control not selected'}
            if args.linux_control:
                loader = out / 'locked_ld_linux'
                shutil.copyfile(inputs / 'rootfs/lib64/ld-linux-x86-64.so.2', loader)
                library = inputs / 'rootfs/lib/x86_64-linux-gnu'
                loader.chmod(0o700)
                report['linux_control'] = {}
                run_linux_control(loader, library, out / 'thread_fixture/pthread_probe.elf',
                                  out / 'linux_control.txt', pthread_markers, report['linux_control'])
                if args.signals:
                    report['signal_linux_control'] = {}
                    run_linux_control(loader, library, signal_elf, out / 'signal_control.txt',
                                      (signal_marker,), report['signal_linux_control'])
                if args.async_signals:
                    report['async_signal_linux_control'] = {}
                    run_linux_control(loader, library, signal_elf, out / 'async_signal_control.txt',
                                      async_signal_markers, report['async_signal_linux_control'], ('async',))
                for name, elf in probe_elfs.items():
                    report[name + '_linux_control'] = {}
                    run_linux_control(loader, library, elf, out / f'{name}_control.txt',
                                      probes[name][0], report[name + '_linux_control'],
                                      (str(inputs / 'rootfs/bin/true'),) if name in ('fd', 'poll', 'rights') else ())
                    if name == 'capacity':
                        text = (out / 'capacity_control.txt').read_bytes()
                        assert re.search(rb'MWH_CAPACITY_PEAK 125 0 \d+ \d+\r?\n', text), text[-500:]
                        assert re.search(rb'MWH_CAPACITY_RELEASE 125 \d+ \d+ \d+ \d+\r?\n', text), text[-500:]
                        report['capacity_linux_control']['extra_pthread_error'] = 0
            thread_sources = [root / 'scripts/prepare_mwh_thread_inputs.py',
                              root / 'tests/fixtures/mwh/thread_inputs.json',
                              root / 'tests/fixtures/mwh/pthread_probe.c',
                              root / 'tests/fixtures/mwh/clone_threads.S']
            report['thread_sources'] = {str(path.relative_to(root)): sha(path) for path in thread_sources}
            if args.signals:
                for name in ('signal_probe.c', 'signal_wait.h'):
                    source = 'tests/fixtures/mwh/' + name
                    report['thread_sources'][source] = sha(root / source)
            for name in probes:
                source = f'tests/fixtures/mwh/{name}_probe.c'
                report['thread_sources'][source] = sha(root / source)
            subprocess.run(['x86_64-elf-as', '--64', str(thread_sources[-1]),
                            '-o', str(out / 'clone_threads.o')], check=True)
            subprocess.run(['x86_64-elf-ld', '-pie', '--dynamic-linker', '/lib64/ld-linux-x86-64.so.2',
                            '-z', 'noexecstack', str(out / 'clone_threads.o'),
                            '-o', str(out / 'clone_threads.elf')], check=True)
            report['clone_elf_sha256'] = sha(out / 'clone_threads.elf')
        with tempfile.TemporaryDirectory(prefix='mwh_dynamic_disk_') as directory:
            disk = Path(directory) / 'work.img'
            create_fat32(disk, 512)
            for name in ['/bin', '/mwh', '/mwh/rootfs', '/mwh/rootfs/bin', '/mwh/rootfs/lib',
                         '/mwh/rootfs/lib/x86_64-linux-gnu', '/mwh/rootfs/lib64']:
                transfer(disk, 'mkdir', name)
            transfer(disk, 'import', '/bin/mwh', binary)
            for name in lock['files']:
                transfer(disk, 'import', '/mwh/rootfs/' + name, inputs / 'rootfs' / name)
            transfer(disk, 'import', '/mwh/rootfs/bin/dynamic_vm', out / 'dynamic_vm.elf')
            if thread_inputs:
                transfer(disk, 'import', '/mwh/rootfs/bin/clone_threads', out / 'clone_threads.elf')
                transfer(disk, 'import', '/mwh/rootfs/bin/pthread_probe', out / 'thread_fixture/pthread_probe.elf')
            if args.signals:
                transfer(disk, 'import', '/mwh/rootfs/bin/signal_probe', signal_elf)
            for name, elf in probe_elfs.items():
                transfer(disk, 'import', '/mwh/rootfs/bin/' + name + '_probe', elf)
            malformed = out / 'malformed.elf'
            data = bytearray((inputs / 'rootfs/bin/true').read_bytes())
            data[0] = 0
            malformed.write_bytes(data)
            transfer(disk, 'import', '/mwh/rootfs/bin/malformed', malformed)
            guest = Guest(system / 'xos-install.iso', 'runtime', work_disk=disk, log_dir=out, cpus=args.cpus)
            guest.expect(b'xos64> ', timeout=45)
            command(guest, 'run', b'xsh> ')
            assert f'[smp] event=runtime online={args.cpus}'.encode() in guest.output
            for pid in range(1, 7):
                command(guest, 'kill ' + str(pid), b'xsh> ')
            command(guest, 'trace on', b'xsh> ')
            baseline = resources(guest)
            report['baseline'] = baseline
            cases = [('/bin/true', 0, None), ('/bin/dynamic_vm', 0, b'MWH_DYNAMIC_VM_PASS\n'), ('/bin/echo MWH_DYNAMIC_ECHO_OK', 0, b'MWH_DYNAMIC_ECHO_OK\r?\n'),
                     ('/bin/malformed', 125, b'MWH_LOAD_FAILED'), ('/bin/missing', 125, b'MWH_LOAD_FAILED'),
                     ('/../bin/true', 125, b'MWH_LOAD_FAILED'), ('/bin/true', 0, None)]
            if thread_inputs:
                cases[2:2] = [('/bin/clone_threads', 0, b'MWH_CLONE_THREADS_PASS\n'),
                              ('/bin/pthread_probe', 0, b'MWH_PTHREAD_PASS\n'),
                              ('/bin/pthread_probe', 0, b'MWH_PTHREAD_PASS\n')]
            if args.signals:
                cases.insert(5, ('/bin/signal_probe', 0, signal_marker + rb'\r?\n'))
            if args.async_signals:
                cases.insert(6, ('/bin/signal_probe async', 0, async_signal_markers[-1] + rb'\r?\n'))
            for name, (markers, _) in probes.items():
                cases.insert(-1, (f'/bin/{name}_probe', 0, markers[-1] + rb'\r?\n'))
                if name == 'memfd':  # Only XOS uses this VMA budget and retry protocol.
                    cases.insert(-1, (pressure_case, 0, pressure_markers[-1] + rb'\r?\n'))
            if args.signals:
                cases.insert(-1, ('/bin/altstack_probe readonly', 139, rb'MWH_SIGNAL_BAD_FRAME 11\r?\n'))
            if args.async_signals:
                cases.insert(-1, ('/bin/sleep_probe long', 0, rb'MWH_SLEEP_LONG_PASS \d+\r?\n'))
            if args.case:
                requested = set(args.case)
                report['selected_cases'] = [case for case, _, _ in cases if case in requested]
                report['omitted_cases'] = [case for case, _, _ in cases if case not in requested]
                unknown = requested - set(report['selected_cases'])
                if unknown:
                    raise ValueError(f'unknown MWH arguments: {sorted(unknown)}')
                report['scope'] = 'selected_dynamic_linux_cases'
                report['not_run'].append('full_default_matrix')
                cases = [item for item in cases if item[0] in requested]
            timeouts = {'/bin/sleep_probe long': 150, '/bin/capacity_probe': 360, pressure_case: 180}
            for arguments, code, marker in cases:
                reply = command(guest, 'exec-driver /bin/mwh ' + arguments, b'xsh> ',
                                timeout=timeouts.get(arguments, 90))
                status_reply = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', reply)
                assert f'kind=exited code={code}'.encode() in status_reply, reply[-8000:]
                if marker:
                    assert re.search(marker, target_text(reply)), reply[-8000:]
                if arguments == '/bin/pthread_probe':
                    observed = pthread_evidence(reply)
                if code == 0:
                    assert b'MWH_TARGET_CODE 0' in status_reply and b'MWH_TARGET_OUTCOME 1' in status_reply, reply[-8000:]
                for _ in range(30):
                    after = resources(guest)
                    if after == baseline:
                        break
                    pump(guest, 0.1)
                assert after == baseline, (baseline, after)
                case = {'arguments': arguments, 'exit': code, 'status': 'passed', 'after': after}
                if arguments == '/bin/pthread_probe':
                    case['pthread_evidence'] = observed
                if arguments == '/bin/signal_probe':
                    case['signal_evidence'] = signal_evidence(reply)
                if arguments == '/bin/signal_probe async':
                    case['async_signal_evidence'] = async_signal_evidence(reply)
                if arguments == pressure_case:
                    case['memfd_pressure_evidence'] = memfd_pressure_evidence(reply)
                for name, (_, collect) in probes.items():
                    if arguments == f'/bin/{name}_probe':
                        case[name + '_evidence'] = collect(reply)
                if arguments == '/bin/altstack_probe readonly':
                    assert b'MWH_TARGET_CODE 139' in reply and b'MWH_TARGET_OUTCOME 1' in reply, reply[-2500:]
                    assert b'MWH_SIGNAL_DELIVER ' not in reply and b'MWH_SIGNAL_RETURN ' not in reply
                if arguments == '/bin/sleep_probe long':
                    elapsed = re.findall(rb'MWH_SLEEP_LONG_PASS (\d+)\r?\n', target_text(reply))
                    assert len(elapsed) == 1 and int(elapsed[0]) >= 60 * 10**9, elapsed
                    assert re.findall(rb'MWH_SLEEP_PARKED (\d+)\r?\n', reply) == [b'1']
                    assert b'MWH_SIGNAL_ASYNC_SLEEP ' not in reply
                    case['long_sleep_ns'] = int(elapsed[0])
                report['cases'].append(case)
                print('PASS', arguments, flush=True)
            verify_system_identity(system, identity)
            for name, entry in lock['files'].items():
                assert sha(inputs / 'rootfs' / name) == entry['sha256']
            assert sha(lock_path) == report['input_lock_sha256']
            assert sha(fixture) == report['vm_fixture_sha256']
            if thread_inputs:
                verify_thread_inputs(thread_inputs)
                assert sha(thread_inputs / 'receipt.json') == report['thread_input_receipt_sha256']
                assert all(sha(root / name) == digest for name, digest in report['thread_sources'].items())
                assert sha(out / 'thread_fixture/pthread_probe.elf') == report['pthread_build']['elf_sha256']
                assert sha(out / 'clone_threads.elf') == report['clone_elf_sha256']
                for name, elf in probe_elfs.items():
                    assert sha(elf) == report[name + '_build']['elf_sha256']
                    if args.linux_control:
                        assert report[name + '_linux_control']['elf_sha256'] == report[name + '_build']['elf_sha256']
            if args.signals:
                assert sha(signal_elf) == report['signal_build']['elf_sha256']
                if args.linux_control:
                    assert report['signal_linux_control']['elf_sha256'] == report['signal_build']['elf_sha256']
                    if args.async_signals:
                        assert report['async_signal_linux_control']['elf_sha256'] == report['signal_build']['elf_sha256']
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
