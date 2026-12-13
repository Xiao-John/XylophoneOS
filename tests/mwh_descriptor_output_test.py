#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Replay the descriptor probes from one dynamic guest serial capture."""
import argparse
from pathlib import Path
import re
from mwh_dynamic_guest import fd_evidence, eventfd_evidence, poll_evidence, epoll_evidence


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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('serial', type=Path)
    replies = parser.parse_args().serial.read_bytes().split(b'xsh> ')[:-1]

    def replay(name, collect):
        command = f'exec-driver /bin/mwh /bin/{name}_probe'.encode()
        matches = [reply for reply in replies if echoed(reply, command)]
        assert len(matches) == 1, (name, len(matches))
        reply = matches[0]
        status = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', reply)
        assert b'kind=exited code=0' in status
        assert b'MWH_TARGET_CODE 0' in status and b'MWH_TARGET_OUTCOME 1' in status
        observed = collect(reply)
        marker = f'MWH_{name.upper()}_PROBE_PASS'.encode()
        reject(collect, reply, reply.replace(marker, marker + b'_BAD', 1))
        return reply, observed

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
    print('PASS four descriptor replies and rejection of damaged markers, calls, results and wait ordering')


if __name__ == '__main__':
    main()
