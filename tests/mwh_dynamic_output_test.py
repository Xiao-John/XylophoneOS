#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the dynamic runner on a captured four-CPU console short write."""
import argparse
from pathlib import Path
from mwh_dynamic_guest import pthread_evidence, target_text


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('serial', type=Path)
    args = parser.parse_args()
    marker = b'MWH_PTHREAD_ROBUST_OWNER_DEATH_PASS'
    raw = args.serial.read_bytes()
    reply = raw[raw.rindex(b'exec-driver /bin/mwh /bin/pthread_probe\n'):]
    trace = b'[domain] event=remote_resume cpu=2 owner=1 generation=78\r\n'
    boundary = b'MWH_RESULT 256\n' + trace + b'MWH_SYSCALL 1\n'
    split = b'MWH_PTHREAD_ROBUS' + boundary + b'T_OWNER_DEATH_PASS'
    assert reply.count(split) == 1 and marker not in reply
    assert b'MWH_TARGET_CODE 0\n' in reply and b'kind=exited code=0' in reply
    assert target_text(reply).count(marker) == 1
    observed = pthread_evidence(reply)
    assert observed['join_parked_addresses'] and observed['clear_tid_wakes'] == [1] * 4
    print('PASS captured short write and remote resume, actual pthread ranges and join')
    for changed in (reply.replace(split, split[:-1]),
                    reply.replace(trace, trace.replace(b'78', b'78x')),
                    reply.replace(boundary, trace),
                    reply.replace(boundary, boundary.replace(b'256', b'257')),
                    reply.replace(boundary, boundary + b'?')):
        assert marker not in target_text(changed)
        try:
            pthread_evidence(changed)
        except AssertionError as error:
            assert error.args[0][0:2] == ('missing pthread behavior', marker)
        else:
            raise AssertionError('damaged marker accepted')
    print('PASS missing byte, malformed trace, missing boundary, invalid length and extra byte rejected')


if __name__ == '__main__':
    main()
