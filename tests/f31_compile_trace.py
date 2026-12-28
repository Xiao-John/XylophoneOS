#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay native compilation commands and process lifetimes from F31 serial logs."""
import argparse
import json
from pathlib import Path
import re

from f31_kernel_rebuild_guest import MAKE, stages
from xypm_format import require


def replay(report, stage, raw):
    lines = raw.decode('utf-8').splitlines()
    binding = report['binding']
    builds = [line for line in lines if line.startswith('[boot] event=kernel_enter ')]
    require(builds == ['[boot] event=kernel_enter arch=x86_64 build=' + binding['system']['build_id']],
            'unexpected kernel')
    plan = {name: targets for name, targets, _ in stages(binding['units']) if name.startswith('compile_')}
    targets = plan[stage['name']]
    expected = [MAKE + name for name in targets] + ['sync']
    commands = [case['command'].replace('${XOS_GUEST_ROOT}', '') for case in stage['cases']]
    require(commands == expected, 'unexpected compile recipe')
    baseline = stage['baseline']
    stats = '[resources] free={} tasks={} completions={}'.format(*baseline)
    start = lines.index('xsh> stats')
    require(lines[start + 1] == stats, 'initial resources')
    body = '\n'.join(lines[start + 2:])
    blocks = re.split(r'(?m)^xsh>(?: |$)', body)
    require(len(blocks) == 2 * len(commands) + 2 and not blocks[0] and not blocks[-1],
            'unexpected shell transcript')
    for index, case in enumerate(stage['cases']):
        block = blocks[1 + 2 * index].splitlines()
        require(block and block[0] == commands[index], 'wrong target')
        require(blocks[2 + 2 * index].splitlines() == ['stats', stats]
                and case['resources_after'] == baseline, 'resources did not return')
        if index == len(targets):
            require(block == ['sync', '[files] sync=ok'] and case['exit_code'] is None, 'missing sync')
            continue
        target = targets[index]
        number = target[5:7]
        source = binding['units'][int(number)]
        driver = f'x86_64-elf-g++ -specs=/native/u{number}.specs -ffreestanding -c {source} -o /kernel/{target}'
        require([line for line in block if line.startswith('x86_64-elf-g++ ')] == [driver],
                'compiler input differs')
        children = []
        live = {}
        for line in block:
            child = re.fullmatch(r'\[process\] event=started pid=(\d+) parent=(\d+)', line)
            freed = re.fullmatch(r'\[task\] event=reclaimed pid=(\d+) pages=[1-9]\d*', line)
            if child:
                pid, parent = child.groups()
                require(pid not in children and (not children or parent in live), 'unexpected child')
                if children:
                    require(parent == children[min(len(children) - 1, 1)], 'wrong compiler parent')
                children.append(pid)
                live[pid] = parent
            elif freed:
                require(freed[1] in live, 'unexpected reclaim')
                require(freed[1] not in live.values(), 'parent reclaimed before child')
                del live[freed[1]]
        require(len(children) == 4 and not live, 'incomplete compiler process tree')
        make = children[0]
        waits = [line for line in block if line.startswith('[wait] ')]
        require(waits == [f'[wait] pid={make} kind=exited code=0'], 'unexpected wait result')
        require(f'[loader] started pid={make} file=/usr/bin/gmake' in block
                and block[-1] == f'[wait] pid={make} kind=exited code=0'
                and case['exit_code'] == 0, 'make failed')
    return targets


def verify(folder, progress=None):
    public = (folder / 'checkpoint.json').exists()
    report = json.loads((folder / ('checkpoint.json' if public else 'report.json')).read_bytes())
    require(report['status'] == 'verified_checkpoint', 'unverified build')
    plan = list(stages(report['binding']['units']))
    done = len(report['stages'])
    require(1 < done < len(plan) and [s['name'] for s in report['stages']] == [p[0] for p in plan[:done]],
            'unexpected stage sequence')
    require(set(report['products']) == {n for _, _, group in plan[:done] for n in group}, 'product set')
    units = []
    for stage in report['stages']:
        if stage['name'].startswith('compile_'):
            name = stage['name'] + ('_serial.txt' if public else '_serial.log')
            units.extend(replay(report, stage, (folder / name).read_bytes()))
    require(units, 'no C++ compilation')
    disk = report['disk_sha256']
    prior = report['products']
    for path in ([progress] if isinstance(progress, Path) else progress or []):
        delta = json.loads((path / 'progress.json').read_bytes())
        require(delta['previous_disk'] == disk, 'different parent disk')
        require(re.fullmatch('[0-9a-f]{64}', delta['disk_sha256']) and delta['disk_sha256'] != disk,
                'invalid next disk')
        disk = delta['disk_sha256']
        stage = delta['stage']
        require(done < len(plan) and stage['name'].startswith('compile_')
                and stage['name'] == plan[done][0], 'unexpected next stage')
        units.extend(replay(report, stage, (path / (stage['name'] + '_serial.txt')).read_bytes()))
        objects = delta['objects']
        expected = {n for _, _, group in plan[:done + 1] for n in group if n.endswith('.o')}
        require(set(objects) == expected, 'incomplete object comparison')
        for key, obj in objects.items():
            guest = obj['guest']
            if key in prior:
                require(all(guest[k] == v for k, v in prior[key].items()), 'prior object changed')
            for item in (guest, obj['host_recipe'], obj['bootstrap']):
                for prefix in ('', 'stripped_'):
                    size = item[prefix + 'bytes']
                    require(type(size) is int and size > 0 and re.fullmatch('[0-9a-f]{64}', item[prefix + 'sha256']),
                            'invalid object metadata')
            stripped = ('stripped_sha256', 'stripped_bytes')
            require(obj['recipe_matches_guest'] is True
                    and all(guest[k] == obj['host_recipe'][k] for k in stripped), 'host recipe mismatch')
            require(obj['bootstrap_matches_guest'] is all(guest[k] == obj['bootstrap'][k] for k in stripped),
                    'inconsistent bootstrap comparison')
            if 'bootstrap_id_offsets' in obj:
                offsets = obj['bootstrap_id_offsets']
                require(all(type(i) is int and 0 <= i <= guest['stripped_bytes'] - 16 for i in offsets)
                        and offsets == sorted(set(offsets)) and bool(offsets) != obj['bootstrap_matches_guest']
                        and obj['bootstrap_with_native_id_sha256'] == guest['stripped_sha256'],
                        'invalid build ID substitution')
        prior = {key: obj['guest'] for key, obj in objects.items()}
        done += 1
    return units


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkpoint', type=Path)
    parser.add_argument('--progress', type=Path, action='append',
                        help='next synced compile checkpoint, repeat in build order')
    args = parser.parse_args()
    print('PASS', *verify(args.checkpoint, args.progress))
