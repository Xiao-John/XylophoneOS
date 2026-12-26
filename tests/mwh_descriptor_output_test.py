#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the descriptor probes from one dynamic guest serial capture."""
import argparse
from pathlib import Path
import re
from mwh_dynamic_guest import (fd_evidence, eventfd_evidence, poll_evidence, epoll_evidence,
                               socket_evidence, rights_evidence, seqpacket_evidence, pwait_evidence,
                               memfd_evidence, pipe_evidence, ipc_mix_evidence, target_text,
                               pressure_case, pressure_markers, memfd_pressure_evidence)


def reject(collect, reply, changed):
    assert changed != reply, ('mutation missed', collect.__name__)
    try:
        collect(changed)
    except AssertionError:
        return
    raise AssertionError(('damaged reply accepted', collect.__name__))


def swap(reply, first, second):
    # Keep counts and intervening scheduler diagnostics intact.
    before, left, rest = reply.partition(first)
    between, right, after = rest.partition(second)
    assert left and right, (first, second)
    return before + right + between + left + after


def echoed(reply, command):
    # The shell echoes individual characters. A complete migration trace
    # may split that echo. Only command lookup uses this normalized view.
    echo = re.sub(rb'\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n', b'', reply)
    return command in echo.splitlines()


def check_ipc_mix(replay):
    mix, observed = replay('ipc_mix', ipc_mix_evidence)
    reject(ipc_mix_evidence, mix, swap(mix, b'MWH_SOCKET_PARK 2', b'MWH_SOCKET_WAKE 2'))
    reject(ipc_mix_evidence, mix, mix.replace(b'MWH_SYSCALL 46', b'MWH_SYSCALL 47', 1))
    reject(ipc_mix_evidence, mix, mix.replace(b'MWH_MEMFD_SHARE 0', b'MWH_MEMFD_SHARE 1', 1))
    first, second = observed['shared_addresses']
    reject(ipc_mix_evidence, mix, mix.replace(f'MWH_RESULT {second}'.encode(), f'MWH_RESULT {first}'.encode()))
    reject(ipc_mix_evidence, mix, mix.replace(b'MWH_MEMFD_UNMAP 0', b'', 1))
    reject(ipc_mix_evidence, mix, swap(mix, b'MWH_EPOLL_PARKED 2', b'MWH_EPOLL_WAKE 2'))
    before, _, after = mix.rpartition(b'MWH_SYSCALL 233')
    reject(ipc_mix_evidence, mix, before + after)
    reject(ipc_mix_evidence, mix, re.sub(rb'(MWH_SYSCALL 232\r?\nMWH_RESULT )0(?=\r?\n)',
                                        rb'\g<1>1', mix, count=1))
    before, wake, after = mix.rpartition(b'MWH_EPOLL_WAKE 2')
    reject(ipc_mix_evidence, mix, before + after)
    bad_eof = re.sub(rb'(MWH_SYSCALL 0\r?\nMWH_RESULT )0(?=\r?\n)', rb'\g<1>1', after, count=1)
    reject(ipc_mix_evidence, mix, before + wake + bad_eof)


def check_pressure(replay):
    collect = memfd_pressure_evidence
    reply, observed = replay('memfd', collect, pressure_case, pressure_markers[-1])
    prefix, start, body = reply.partition(b'MWH_SYSCALL 319')
    alias = observed['base_address'] + 4 * 4096
    for original, damaged in (
            (b'MWH_MEMFD_SHARE 2', b'MWH_MEMFD_SHARE 0'),
            (f'MWH_RESULT {alias}'.encode(), f'MWH_RESULT {alias + 4096}'.encode()),
            (b'MWH_RESULT -12', b'MWH_RESULT -5'),
            (b'MWH_PAGE_RESOURCE 8', b'MWH_PAGE_RESOURCE 9'),
            (b'MWH_PAGE_RESOURCE 9', b''),
            (b'MWH_PAGE_RETRY_RESULT -7', b'MWH_PAGE_RETRY_RESULT 0'),
            (b'MWH_MEMFD_UNMAP 0', b''),
            (b'MWH_MEMFD_UNMAP 1', b'MWH_MEMFD_UNMAP 0'),
            (b'MWH_RESULT -14', b'MWH_RESULT 1')):
        reject(collect, reply, prefix + start + body.replace(original, damaged, 1))
    reject(collect, reply, swap(reply, b'MWH_PAGE_RESOURCE 9', b'MWH_MEMFD_UNMAP 0'))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('serial', type=Path)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument('--prefix-only', action='store_true', help='check only fd through epoll')
    selection.add_argument('--case', choices=['/bin/ipc_mix_probe', pressure_case], help='replay one standalone case')
    args = parser.parse_args()
    replies = args.serial.read_bytes().split(b'xsh> ')[:-1]

    def replay(name, collect, arguments=None, marker=None):
        arguments = arguments or f'/bin/{name}_probe'
        command = f'exec-driver /bin/mwh {arguments}'.encode()
        matches = [reply for reply in replies if echoed(reply, command)]
        assert len(matches) == 1, (arguments, len(matches))
        reply = matches[0]
        status = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', reply)
        assert b'kind=exited code=0' in status
        assert b'MWH_TARGET_CODE 0' in status and b'MWH_TARGET_OUTCOME 1' in status
        observed = collect(reply)
        marker = marker or f'MWH_{name.upper()}_PROBE_PASS'.encode()
        # Locate the final marker byte even when a short write splits it.
        end, = [m.end() for m in re.finditer(rb'S(?=\r?\n|MWH_RESULT )', reply)
                if target_text(reply[:m.end()]).endswith(marker)]
        reject(collect, reply, reply[:end] + b'_BAD' + reply[end:])
        return reply, observed

    if args.case == pressure_case:
        check_pressure(replay)
        print('PASS standalone memfd pressure reply and rejection of damaged evidence')
        return
    if args.case:
        check_ipc_mix(replay)
        print('PASS standalone IPC mix reply and rejection of damaged evidence')
        return
    fd, _ = replay('fd', fd_evidence)
    command = b'exec-driver /bin/mwh /bin/fd_probe'
    split = b'exec-driver[sched] event=migrate pid=9 from=2 to=0\r\n /bin/mwh /bin/fd_probe\n'
    assert echoed(split, command) and not echoed(split.replace(b'to=0', b'to=x'), command)
    reject(fd_evidence, fd, fd.replace(b'MWH_SYSCALL 292', b'MWH_SYSCALL 293', 1))
    reject(fd_evidence, fd, re.sub(rb'(MWH_FD_WRITEV_PASS\r?\nMWH_RESULT )19(?=\r?\n)', rb'\g<1>18', fd))
    event, _ = replay('eventfd', eventfd_evidence)
    reject(eventfd_evidence, event, swap(event, b'MWH_SIGNAL_RESTART 6', b'MWH_SIGNAL_RETURN 10'))
    reject(eventfd_evidence, event, event.replace(b'MWH_EVENTFD_WRITE_PARKED 3', b'', 1))
    poll, _ = replay('poll', poll_evidence)
    reject(poll_evidence, poll, swap(poll, b'MWH_POLL_PARKED 2', b'MWH_POLL_WAKE 2'))
    reject(poll_evidence, poll, re.sub(rb'MWH_SYSCALL 7\r?\n(?=MWH_POLL_PARKED 1)', b'', poll, count=1))
    epoll, observed = replay('epoll', epoll_evidence)
    _, winner, loser = observed['wake']
    repark = f'MWH_EPOLL_PARKED {loser}'.encode()
    reject(epoll_evidence, epoll, swap(epoll, f'MWH_EPOLL_WAKE {winner}'.encode(), repark))
    before, _, after = epoll.rpartition(repark)
    reject(epoll_evidence, epoll, before + after)
    if args.prefix_only:
        print('PASS first four descriptor replies and rejection of damaged evidence')
        return

    socket, _ = replay('socket', socket_evidence)
    reject(socket_evidence, socket, swap(socket, b'MWH_SIGNAL_RESTART 4', b'MWH_SIGNAL_RETURN 10'))
    reject(socket_evidence, socket, socket.replace(b'MWH_SIGNAL_DELIVER 13', b'', 1))
    rights, _ = replay('rights', rights_evidence)
    reject(rights_evidence, rights, swap(rights, b'MWH_SOCKET_PARK 2', b'MWH_SOCKET_WAKE 2'))
    reject(rights_evidence, rights, rights.replace(b'MWH_SYSCALL 47', b'MWH_SYSCALL 46', 1))
    packet, _ = replay('seqpacket', seqpacket_evidence)
    reject(seqpacket_evidence, packet, swap(packet, b'MWH_SOCKET_PARK 2', b'MWH_SOCKET_WAKE 2'))
    reject(seqpacket_evidence, packet, re.sub(rb'(MWH_SYSCALL 1\r?\nMWH_RESULT )0(?=\r?\n)',
                                             rb'\g<1>1', packet, count=1))
    reject(seqpacket_evidence, packet, re.sub(rb'MWH_SYSCALL 0\r?\nMWH_RESULT 0\r?\n', b'', packet, count=1))
    pwait, _ = replay('pwait', pwait_evidence)
    reject(pwait_evidence, pwait, pwait.replace(b'MWH_PWAIT_SIGSETSIZE 8', b'MWH_PWAIT_SIGSETSIZE 16', 1))
    reject(pwait_evidence, pwait, pwait.replace(b'MWH_PWAIT_TIMEOUT 1', b'', 1))
    reject(pwait_evidence, pwait, swap(pwait, b'MWH_POLL_PARKED 2', b'MWH_POLL_WAKE 2'))
    prefix, park, tail = pwait.partition(b'MWH_EPOLL_PARKED 4')
    reject(pwait_evidence, pwait, prefix + park + swap(tail, b'MWH_SIGNAL_DELIVER 10', b'MWH_PWAIT_TIMEOUT 4'))
    memfd, _ = replay('memfd', memfd_evidence)
    reject(memfd_evidence, memfd, memfd + b'MWH_MEMFD_REUSE_PASS 40\n')
    reject(memfd_evidence, memfd, swap(memfd, b'MWH_MEMFD_SHARE 1', b'MWH_MEMFD_UNMAP 1'))
    reject(memfd_evidence, memfd, memfd.replace(b'MWH_MEMFD_SHARE 0', b'MWH_MEMFD_SHARE 1', 1))
    reject(memfd_evidence, memfd, memfd.replace(b'MWH_MEMFD_UNMAP 0', b'', 1))
    reject(memfd_evidence, memfd, memfd.replace(b'MWH_RESULT -16', b'MWH_RESULT -1', 1))
    reject(memfd_evidence, memfd, re.sub(rb'MWH_SYSCALL 18(?=\r?\n)', b'MWH_SYSCALL 17', memfd, count=1))
    prefix, start, tail = memfd.partition(b'MWH_SYSCALL 319')
    reject(memfd_evidence, memfd, prefix + start + tail.replace(b'MWH_MMAP_FLAGS 2', b'MWH_MMAP_FLAGS 1', 1))
    pipe, _ = replay('pipe', pipe_evidence)
    reject(pipe_evidence, pipe, swap(pipe, b'MWH_PIPE_PARK 3', b'MWH_PIPE_WAKE 3'))
    reject(pipe_evidence, pipe, pipe.replace(b'MWH_SIGNAL_DELIVER 13', b'', 1))
    reject(pipe_evidence, pipe, swap(pipe, b'MWH_SIGNAL_RESTART 5', b'MWH_SIGNAL_RETURN 10'))
    before, park, after = pipe.rpartition(b'MWH_PIPE_PARK 5')
    reject(pipe_evidence, pipe, before + after)
    # The write that wakes the restarted reader can include a kernel trace.
    start = re.search(rb'MWH_SYSCALL 1\r?\n', after).end()
    capture = b'[domain] event=interrupt_capture kind=3 cpu=2 owner=2 tid=31\r\n'
    traced = before + park + after[:start] + capture + after[start:]
    assert pipe_evidence(traced) == pipe_evidence(pipe)
    reject(pipe_evidence, pipe, traced.replace(capture, capture.replace(b'tid=31', b'tid=?')))
    reject(pipe_evidence, pipe, re.sub(rb'(MWH_SYSCALL 20\r?\nMWH_RESULT )-11(?=\r?\n)',
                                       rb'\g<1>1', pipe, count=1))
    check_ipc_mix(replay)
    check_pressure(replay)
    print('PASS eleven descriptor probes, memfd pressure and rejection of damaged evidence')


if __name__ == '__main__':
    main()
