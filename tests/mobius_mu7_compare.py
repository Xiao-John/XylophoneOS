#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compare validated MU7 boots, keeping application and storage changes separate."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
from statistics import median

from mobius_mu7_segments import labels, milliseconds, require, split_sample


def totals(row):
    return (row['resources'], {k: v for k, v in row['ipc'].items() if k != 'at_ns'},
            {k: v for k, v in row.get('mobius', {}).items() if k != 'sampled_at_ns'})


def timings(report):
    require(report['status'] == 'passed' and len(report['samples']) == report['rounds'] > 0,
            'incomplete launch series')
    require(report['controller'] == '/usr/bin/mobius-session.elf', 'diagnostic controller')
    installed = report['installed']
    require(installed['controller_pins'] == {
        label: installed['elfs']['/usr/bin/' + filename + '.elf']
        for label, filename in [('desktop', 'mobius'), ('demo', 'qt_demo'), ('notes', 'notes')]
    }, 'controller pins differ from installed applications')
    storage = report['storage']
    expected = {'ata': ('ata_primary_master', 0, 'dma_denied'),
                'virtio': ('virtio_blk_modern', 49, 'trusted_device_no_iommu')}
    require((storage['backend'], storage['pci_instance'], storage['dma_remapping']) ==
            expected.get(report['work_disk_backend']), 'invalid storage profile')
    times = []
    for sample in report['samples']:
        require(sample['initial_disk_sha256'] == report['disk_sha256'], 'unexpected boot disk')
        for initial, final in [('baseline', 'after_services'), ('with_graphics', 'after_logout')]:
            require(sample[final] and totals(sample[initial]) == totals(sample[final][-1]),
                    'unrecovered resources')
        wall = sample['elapsed_wall_s']
        durations = dict(sample['durations_wall_s'])
        for label in labels:
            start = 0 if label == 'desktop' else milliseconds(wall[label + '_selected'])
            for event in ('started', 'ready'):
                key = label + ('_to_start' if event == 'started' else '_to_ready')
                durations[key] = (milliseconds(wall[label + '_' + event]) - start) / 1000
        for label in ('notes', 'reopened'):
            durations[label + '_to_key'] = (milliseconds(wall[label + '_input']) -
                                            milliseconds(wall[label + '_selected'])) / 1000
        durations['session_to_logout'] = wall['logout']
        frames = ['desktop', 'demo', 'notes', 'survivor', 'reopened']
        require(set(sample['frames']) == set(frames), 'incomplete scanouts')
        spans = split_sample({**sample, 'scanouts': frames, 'durations_wall_s': durations})
        times.append({name: span['total'] for name, span in spans.items()})
    return times


def read_series(path):
    raw = path.name == 'report.json'
    files = {} if raw else json.loads(path.with_name('manifest.json').read_bytes())['files']

    def verified(file):
        data = file.read_bytes()
        require(hashlib.sha256(data).hexdigest() == files[file.name], 'invalid series manifest')
        return data

    report = json.loads(path.read_bytes() if raw else verified(path))
    for index, sample in enumerate(report['samples'], 1):
        if raw:
            serial = (path.parent / f'boot_{index}' / 'mu7_serial.log').read_bytes()
            require(hashlib.sha256(serial).hexdigest() == sample['serial_sha256'], 'serial digest mismatch')
        else:
            serial = gzip.decompress(verified(path.with_name(f'{path.stem}{index}.serial.log.gz')))
        starts = [line for line in serial.splitlines() if line.startswith(b'MU1_APP_STARTED ')]
        expected = ['MU1_APP_STARTED id={id} pid={pid} generation={generation}'.format(**app).encode()
                    for app in sample['launches']]
        require(starts == expected and b'MU1_SESSION_REAPED children=2' in serial, 'invalid session trace')
    return report


def compare(before, after, storage=False):
    common = ['cpus', 'profile_sha256', 'qemu', 'runner_sha256']
    if storage:
        common.extend(['disk_sha256', 'installed'])
        require(before['work_disk_backend'] != after['work_disk_backend'], 'expected distinct storage')
    else:
        require(before['installed']['widgets_kit_sha256'] == after['installed']['widgets_kit_sha256'],
                'changed Qt kit')
        common.extend(['work_disk_backend', 'storage', 'system_manifest_sha256', 'iso_sha256', 'system_build_id'])
        require(before['installed']['elfs'] != after['installed']['elfs'], 'expected distinct applications')
    for key in common:
        require(before[key] == after[key], 'changed comparison input: ' + key)
    left, right = timings(before), timings(after)
    require(len(left) == len(right), 'unpaired samples')
    result = {}
    for key in labels:
        a, b = [row[key] for row in left], [row[key] for row in right]
        result[key] = {'before_ms': a, 'after_ms': b, 'median_delta_ms': median(y - x for x, y in zip(a, b)),
                       'reduction_pct': round(100 * (1 - median(b) / median(a)), 2)}
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    parser.add_argument('--storage', action='store_true')
    args = parser.parse_args()
    print(json.dumps(compare(read_series(args.before), read_series(args.after), args.storage), indent=2))
