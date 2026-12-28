#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the five published MU7 launches, separating host-observed milestones."""
import argparse
import hashlib
import json
import math
from pathlib import Path
from statistics import median

report_dir = Path(__file__).resolve().parents[1] / 'docs/reports/mu7_integrated_1228'
labels = ('desktop', 'demo', 'notes', 'reopened')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def milliseconds(value):
    require(type(value) in (float, int) and 0 <= value <= 2**40, 'invalid wall time')
    scaled = value * 1000
    require(math.isclose(scaled, round(scaled), rel_tol=0, abs_tol=1e-6), 'expected millisecond precision')
    return round(scaled)


def split_sample(sample):
    require(sample['status'] == 'passed' and sample['scanouts'] ==
            ['desktop', 'demo', 'notes', 'survivor', 'reopened'], 'missing scanout')
    launches = sample['launches']
    require([row['id'] for row in launches] == ['friends.qt_demo', 'xos.notes', 'xos.notes']
            and len({row['pid'] for row in launches}) == 3, 'expected three distinct children')
    times = {key: milliseconds(value) for key, value in sample['elapsed_wall_s'].items()}
    durations = {key: milliseconds(value) for key, value in sample['durations_wall_s'].items()}
    result = {}
    previous = 0
    for label in labels:
        if label == 'reopened':
            require(previous <= times['survivor_scanout'], 'missing Notes close before reopen')
            previous = times['survivor_scanout']
        selected = 0 if label == 'desktop' else times[label + '_selected']
        opening = 0 if label == 'desktop' else times[label + '_opening']
        started, ready, visible = [times[label + suffix] for suffix in ('_started', '_ready', '_scanout')]
        require(previous <= selected <= opening <= started <= ready <= visible and visible > selected,
                'invalid milestone order for ' + label)
        require((started - selected, ready - selected, visible - selected) ==
                (durations[label + '_to_start'], durations[label + '_to_ready'], durations[label]),
                'inconsistent durations for ' + label)
        spans = {'started_to_ready': ready - started, 'ready_to_scanout': visible - ready,
                 'total': visible - selected}
        if label == 'desktop':
            spans['command_to_started'] = started
        else:
            spans['selected_to_opening'] = opening - selected
            spans['opening_to_started'] = started - opening
        previous = visible
        if label in ('notes', 'reopened'):
            previous = times[label + '_input']
            require(previous >= visible and previous - selected == durations[label + '_to_key'],
                    'inconsistent editor input time')
            spans['scanout_to_key_log'] = previous - visible
        result[label] = spans
    require(previous <= times['logout'] == durations['session_to_logout'], 'invalid logout')
    return result


def analyze(report, disk):
    samples = report['samples']
    require(report['status'] == 'passed' and [row['sample'] for row in samples] == list('12345'),
            'expected five ordered runs')
    require(all(row['online_cpus'] == report['cpus'] and row['initial_disk_sha256'] == disk
                for row in samples), 'mixed disk or CPU configuration')
    rows = [split_sample(row) for row in samples]
    summary = {}
    for label in labels:
        runs = [row[label] for row in rows]
        spans = {name: median(run[name] for run in runs) for name in runs[0]}
        main = 'command_to_started' if label == 'desktop' else 'opening_to_started'
        shares = [100 * run[main] / run['total'] for run in runs]
        summary[label] = {'median_ms': spans, 'main_interval': main,
                          'median_share_pct': round(median(shares), 2),
                          'min_share_pct': round(min(shares), 2)}
    deltas = [row['reopened']['total'] - row['notes']['total'] for row in rows]
    return {'cpus': report['cpus'], 'summary': summary, 'reopened_minus_notes_ms': deltas,
            'paired_median_ms': median(deltas), 'faster_reopens': sum(x < 0 for x in deltas),
            'samples_ms': rows}


def replay(folder):
    manifest = json.loads((folder / 'manifest.json').read_bytes())
    files = set(folder.iterdir())
    expected = {folder / name for name in ('README.md', 'events.txt', 'inputs.json', 'startup.json', 'manifest.json')}
    require(files == expected and all(f.is_file() and not f.is_symlink() for f in files), 'invalid report files')
    data = {file.name: file.read_bytes() for file in files if file.name != 'manifest.json'}
    hashes = {name: hashlib.sha256(blob).hexdigest() for name, blob in data.items()}
    require(manifest == {'version': 1, 'files': hashes}, 'report manifest mismatch')
    return analyze(json.loads(data['startup.json']), json.loads(data['inputs.json'])['disk_sha256'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report', type=Path, default=report_dir)
    args = parser.parse_args()
    print(json.dumps(replay(args.report), indent=2))
