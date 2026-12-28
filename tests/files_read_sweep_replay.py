#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Verify the five fixed Files runs against their independent serial captures."""
import gzip
import hashlib
import json
from pathlib import Path
import re

folder = Path(__file__).resolve().parents[1] / 'docs/reports/mobius_io_1228'


def require(condition, label):
    if not condition:
        raise ValueError(label)


def main():
    files = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in folder.iterdir()
             if p.name != 'manifest.json'}
    require(json.loads((folder / 'manifest.json').read_bytes()) == {'version': 1, 'files': files}, 'manifest')
    runs = json.loads((folder / 'files.json').read_bytes())
    driver = 'src/user/drivers/virtio_block.cpp'
    service = 'src/user/services/files.cpp'
    changes = {'base': set(), 'poll': {driver}, 'both': {driver, service}}
    require(set(runs) == {'base_ata', 'both_ata', 'base_virtio', 'poll_virtio', 'both_virtio'}, 'series')
    for name, row in runs.items():
        variant, backend = name.split('_')
        require(row['status'] == 'passed' and row['backend'] == backend and row['cpus'] == 1, name)
        require(set(row['source_changes']) == changes[variant], name)
        for key in ('elf_sha256', 'disk_sha256', 'inputs', 'qemu'):
            require(row[key] == runs['base_ata'][key], key)
        require(row['before_graphics'] == row['after_graphics'] and
                row['with_graphics'] == row['after_kill'], 'resource drift')
        serial = gzip.decompress((folder / (name + '.serial.log.gz')).read_bytes())
        elapsed = [int(n) for n in re.findall(rb'STREAM_PASSED elapsed_ns=(\d+)', serial)]
        first, = row['samples']
        require(len(elapsed) == 3 and elapsed[0] == first['read_ns'] and
                elapsed[-1] == row['reopened']['read_ns'], 'timing')
        if backend == 'virtio':
            prefix, rest = serial.split(b'exec-file /reader.elf once', 1)
            pattern = rb'\[storage-queue\].* submitted=(\d+) completed=(\d+) failures=0'
            initial = re.findall(pattern, prefix)[-1]
            final = re.findall(pattern, rest)[0]
            require(initial[0] == initial[1] and final[0] == final[1] and
                    int(final[1]) - int(initial[1]) == first['command_requests'] == 1507, 'queue')
        print(name, first['read_ns'], row['reopened']['read_ns'])


if __name__ == '__main__':
    main()
