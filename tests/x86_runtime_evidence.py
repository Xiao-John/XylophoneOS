#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay serial portions of the primary BIOS and pinned emulator qualification."""
import hashlib
import json
from pathlib import Path
import re

from dual_isa_runtime_evidence import entered, records, require, verify_applications
from mwh_execution_domain_guest import live_vm_trace, verify_live_vm


root = Path(__file__).resolve().parents[1] / 'docs/reports/x86_runtime_1228'


def replay_updates(raw, cpus):
    updates = []
    for block in re.split(rb'(?m)^xsh> exec-driver /bin/domain_probe ', raw)[1:]:
        case = block.splitlines()[0].decode()
        if not case.startswith('/bin/live_vm '):
            continue
        record, events = live_vm_trace(block, case)
        verify_live_vm(block, record, events, cpus)
        updates.append(record)
    return updates


def check_resources(raw, baseline):
    counts = re.findall(rb'\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)', raw)
    require(len(counts) > 1 and all(list(map(int, row)) == baseline for row in (counts[0], counts[-1])),
            'resource totals changed')


def check_strict(logs, report):
    strict = report['strict']
    for name in ('strict_first', 'strict_repeat'):
        entered(logs[name], report, cpus=4)
        check_resources(logs[name], strict['baseline'])
    first, = replay_updates(logs['strict_first'], 4)
    require(first['first_attempt_failures'] == strict['first_attempt_failures'] == [[12, 9, 3, 0, 826366246, -7]],
            'initial refusal')
    require(first['tlb_wait_failed'] == strict['tlb_wait_failed'] and len(first['tlb_wait_failed']) == 1,
            'TLB deadline')
    require(first['recovered_passes'] == strict['recovered_passes'] == 1 and strict['first_status'] == 'failed',
            'strict failure and recovery')
    repeat = replay_updates(logs['strict_repeat'], 4)
    require([v['total'] for v in repeat] == strict['repeat_counts'] == [42, 12, 13, 16], 'strict repeat coverage')
    require(all(not v['first_attempt_failures'] and not v['tlb_wait_failed'] for v in repeat),
            'strict repeat required recovery')


def check_linux(logs, report, cpus):
    process, domain, pair, ubuntu = (report[f'{name}_{cpus}'] for name in ('process', 'domain', 'pair', 'ubuntu'))
    raw = {key: logs[f'{key}_{cpus}'] for key in ('process', 'domain', 'pair', 'ubuntu', 'xvfb')}
    require(process['baseline'] == pair['baseline'], 'different baseline for same system')
    run = {'before_and_after': process['baseline'], 'domain_baseline': domain['baseline'],
           'domain': domain['passed'], 'v11': process['passed']}
    same = {'probe': process['probe_sha256'], 'ubuntu_files': ubuntu['files'],
            'x11': pair['clients'], 'x11_band_rgb': pair['band_rgb']}
    verify_applications(raw, cpus, report, run, same)
    events = replay_updates(raw['domain'], cpus)
    require([v['total'] for v in events] == [42, 12, 13, 16] and domain['page_updates'] == 83,
            'incomplete page updates')
    require(sum(v['recovered_passes'] for v in events) == domain['recovered'], 'unreported recovery')


def main():
    manifest = json.loads((root / 'manifest.json').read_bytes())
    files = {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in root.iterdir() if f.name != 'manifest.json'}
    require(manifest == {'version': 1, 'files': files}, 'report manifest')
    report = json.loads((root / 'runs.json').read_bytes())
    require(report['build_id'] == 'ac661b51ec46d17a' and report['qemu'] == 'QEMU emulator version 11.1.3',
            'system or emulator changed')
    require(len(report['smoke']) == 10 and sum(len(row['checks']) for row in report['smoke'].values()) == 79,
            'incomplete smoke inventory')
    smoke = records({'serial': report['smoke_serial']}, 22, root)
    for name in ('process_smoke_serial.log', 'e08_2048_boot1_serial.log'):
        raw = smoke[name]
        entered(raw, report)
        require(b'page_pressure=65536' in raw and b'rollback=stable' in raw and b'[primitive] FAILED' not in raw,
                'page pressure rollback')
    logs = records({'serial': report['application_serial']}, 14, root)
    for name, cpus in (('placement', 1), ('stacks', 4)):
        entered(logs[name], report, cpus=cpus)
        check_resources(logs[name], report[name]['baseline'])
    check_strict(logs, report)
    for cpus in (1, 4):
        check_linux(logs, report, cpus)
    for key in ('clients', 'band_rgb'):
        require(report['pair_1'][key] == report['pair_4'][key], 'X11 inputs or scanout differ')
    require(report['process_1']['probe_sha256'] == report['process_4']['probe_sha256'], 'different Linux probes')
    print('PASS 22 smoke records, two MWH/Xvfb groups, strict refusal and repeat, placement and dispatch')


if __name__ == '__main__':
    main()
