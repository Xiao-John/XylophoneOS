# SPDX-License-Identifier: Apache-2.0
from pathlib import Path
from hashlib import sha256
import sys
import re
import json
sys.path.insert(0, 'tests')
from mwh_dynamic_guest import capacity_evidence

folder = Path('docs/reports/mwh_pthread_capacity')
failed = (folder / 'preflight_127_failed.serial.txt').read_bytes()
assert sha256(failed).hexdigest() == '288f3e2428e8b5abcd826ef386fef12cc301cef742a5fbf4b0e75927263f7756'
assert [int(tid) for tid in re.findall(rb'MWH_SYSCALL 56\r?\nMWH_RESULT (-?\d+)\r?\n', failed)] == list(range(2,127)) + [-11]
assert failed.count(b'MWH_FUTEX_PARKED ') == 125
assert b'MWH_CAPACITY_CREATE_FAIL 125 11' in failed and b'MWH_TARGET_CODE 2' in failed
assert failed.count(b'[task] event=reclaimed pid=') >= 3
assert b'MWH_CAPACITY_PROBE_PASS' not in failed
print('PASS recorded preflight refusal with 125 live workers and no pass marker')
for source in ('', 'ci_'):
    for cpu in (1, 4):
        stem = source + 'dynamic_' + str(cpu)
        report = json.loads((folder / (stem + '.json')).read_bytes())
        serial = (folder / (stem + '.serial.txt')).read_bytes()
        begin = serial.index(b'exec-driver /bin/mwh /bin/capacity_probe')
        case = serial[begin:serial.index(b'xsh> ', begin)]
        observed = capacity_evidence(case)
        assert [observed] == [entry['capacity_evidence'] for entry in report['cases'] if 'capacity_evidence' in entry]
        edits = {
            'budget': (b'MWH_CLONE_TREE_THREADS 128', b'MWH_CLONE_TREE_THREADS 127'),
            'refusal': (b'MWH_SYSCALL 56\nMWH_RESULT -11', b'MWH_SYSCALL 56\nMWH_RESULT -12'),
            'misdirected': (b'MWH_SIGNAL_ASYNC_WAIT 65', b'MWH_SIGNAL_ASYNC_WAIT 66'),
            'rewind': (b'MWH_SIGNAL_RESTART 126', b'MWH_SIGNAL_RESTART 65'),
            'wake': (b'MWH_FUTEX_VALUE 2147483647\nMWH_RESULT 125', b'MWH_FUTEX_VALUE 2147483647\nMWH_RESULT 124'),
            'clear': (b'MWH_CLEAR_TID_WAKE ', b'MWH_CLEAR_TID_NONE '),
            'tid_reuse': (b'MWH_CAPACITY_RELEASE 125 2 65 126 127', b'MWH_CAPACITY_RELEASE 125 2 65 126 126'),
        }
        for label, (before, after) in edits.items():
            assert before in case, label
            try:
                capacity_evidence(case.replace(before, after, 1))
            except (ValueError, AssertionError):
                continue
            raise AssertionError(label)
        # A pairing marker alone must not allow a replay with a missing re-park.
        head, restart = case.split(b'MWH_SIGNAL_RESTART 65')
        assert b'MWH_FUTEX_PARKED ' in restart
        try:
            capacity_evidence(head + b'MWH_SIGNAL_RESTART 65' + restart.replace(b'MWH_FUTEX_PARKED ', b'', 1))
        except (ValueError, AssertionError):
            pass
        else:
            raise AssertionError('missing re-park')
        print('PASS', stem, 'source serial replay and 8 rejected mutations', observed['worker_join_wakes'], 'join wakes')
