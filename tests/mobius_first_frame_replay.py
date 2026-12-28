#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the single-CPU desktop records and their independent serial logs."""
import gzip
import hashlib
import json
from pathlib import Path
import re
from statistics import median

from mobius_mu7_compare import compare, read_series, timings, totals
from mobius_mu7_segments import milliseconds, require

root = Path(__file__).resolve().parents[1] / 'docs/reports/mobius_first_frame_1228'


def desktop_series(name, count, reference):
    report = json.loads((root / (name + '.json')).read_bytes())
    require(report['status'] == 'passed' and report['rounds'] == len(report['samples']) == count, name)
    for key in ('controller', 'cpus', 'work_disk_backend', 'storage', 'runner_sha256', 'qemu',
                'profile_sha256', 'disk_sha256', 'installed'):
        require(report[key] == reference[key], 'unexpected ' + key)
    values = []
    for index, sample in enumerate(report['samples'], 1):
        serial = gzip.decompress((root / f'{name}{index}.serial.log.gz').read_bytes())
        for marker in (b'[smp] event=runtime online=1 ', b'interactium-session /usr/bin/mobius-session.elf --mu1',
                       b'MU1_SESSION_STARTED ', b'[mobius] ready: Interactium desktop 800x600',
                       b'MU2_DOCK id=xos.notes ', b'MU2_DOCK id=friends.qt_demo ', b'MU1_SESSION_REAPED children=0'):
            require(serial.count(marker) == 1, str(marker))
        require(not sample['launches'] and b'MU1_APP_STARTED' not in serial and b'[panic]' not in serial, name)
        require(sample['initial_disk_sha256'] == report['disk_sha256'] and sample['status'] == 'passed', 'boot')
        for initial, final in [('baseline', 'after_services'), ('with_graphics', 'after_logout')]:
            require(totals(sample[initial]) == totals(sample[final][-1]), 'resource drift')
        wall = sample['elapsed_wall_s']
        start, ready, visible, logout = (milliseconds(wall[key]) for key in
                                         ('desktop_started', 'desktop_ready', 'desktop_scanout', 'logout'))
        require(0 < start <= ready <= visible < logout, 'invalid milestone order')
        require(visible == milliseconds(sample['durations_wall_s']['desktop']), 'inconsistent scanout')
        require(set(sample['frames']) == {'desktop'}, 'missing frame')
        values.append(visible)
    summary = report['summary_wall_s']['desktop']
    require(median(values) == milliseconds(summary['median']) and max(values) == milliseconds(summary['max']),
            'wrong desktop summary')
    print(name, values, 'median_ms', median(values), 'max_ms', max(values))
    return report


def verify_readers(ata, virtio):
    checks = json.loads((root / 'checks.json').read_bytes())
    for cpu in (1, 4):
        for kind in ('ver_small', 'ver_large', 'sweep_bulk', 'sweep_narrow'):
            name = f'{kind}_{cpu}'
            row = checks[name]
            boot = ata if kind.startswith('ver_') else virtio
            serial = gzip.decompress((root / (name + '.serial.log.gz')).read_bytes())
            require(row['iso_sha256'] == boot['iso_sha256'] and row['status'] == 'passed' and
                    row['cpus'] == cpu and f'event=runtime online={cpu} '.encode() in serial, name)
            if kind.startswith('ver_'):
                require(b'VERIFIED_SINGLE_PASS accepted' in serial and b'VERIFIED_SINGLE_PASS denied' in serial and
                        b'VERIFIED_STREAM budget' in serial, name)
                for case in ('good', 'altered', 'budget'):
                    result = row['observations'][case]
                    bulk = kind == 'ver_large' and case != 'budget'
                    size = row['image_bytes']
                    chunk = 262144 if bulk else 3798
                    reads = (size + chunk - 1) // chunk
                    require(result['digest_bytes'] == size and result['digest_reads'] == reads and
                            result['snapshots'] == (reads if bulk else 0) and
                            bool(result['followup_reads']) == (case == 'budget') and
                            row['after_' + case] == row['baseline'], name + ' ' + case)
                    text = 'VERIFIED_IO digest_reads={digest_reads} digest_bytes={digest_bytes} ' \
                           'followup_reads={followup_reads} snapshots={snapshots}'
                    require(text.format(**result).encode() in serial, 'reader trace')
            else:
                require(row['snapshot'] == (kind == 'sweep_bulk') == (b'SNAPSHOT_CHECKS_PASSED' in serial)
                        and row['before_graphics'] == row['after_graphics']
                        and row['after_kill'] == row['with_graphics'], name)
                times = re.findall(rb'STREAM_PASSED elapsed_ns=(\d+)', serial)
                require(len(times) == 4 and int(times[0]) == row['samples'][0]['read_ns']
                        and int(times[-1]) == row['reopened']['read_ns'], 'read trace')
    print('PASS 1/4 CPU loader and read sweeps')


def main():
    files = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in root.iterdir() if p.name != 'manifest.json'}
    require(json.loads((root / 'manifest.json').read_bytes()) == {'version': 1, 'files': files}, 'manifest')
    ata = read_series(root / 'ata.json')
    virtio = read_series(root / 'virtio.json')
    require(virtio['cpus'] == 1 and virtio['work_disk_backend'] == 'virtio', 'single CPU Virtio disk')
    verify_readers(ata, virtio)
    print('full launches', compare(ata, virtio, storage=True))
    current = desktop_series('cold', 5, virtio)
    old = desktop_series('fallback', 1, virtio)
    baseline = read_series(root / 'baseline.json')
    print('previous ATA', timings(baseline))
    reference = desktop_series('previous', 1, {**virtio, 'installed': baseline['installed'],
                                               'disk_sha256': baseline['disk_sha256']})
    require(current['iso_sha256'] == virtio['iso_sha256'] != old['iso_sha256'] == reference['iso_sha256'],
            'wrong system pairing')
    require(current['samples'][0]['frames']['desktop'] == 'desktop.png', 'published sample')
    require(milliseconds(current['summary_wall_s']['desktop']['max']) <= 5000, 'above target')


if __name__ == '__main__':
    main()
