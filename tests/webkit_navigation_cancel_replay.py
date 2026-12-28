#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay the fixed ClarkE reader's cancellation scanouts and resource checks."""
import gzip
import json
from pathlib import Path
import re

from PIL import Image

from webkit_qt_viewport_guest import ROOT, atlas, digest, navigation_cancelled, require


def check_frames(frames):
    original = frames['marked'].crop((197, 20, 474, 44)).tobytes()
    for name, frame in frames.items():
        require(atlas(frame, 696, name != 'after_cancel'), 'Unexpected bookmark or layout: ' + name)
        require(frame.crop((197, 20, 474, 44)).tobytes() == original, 'Location changed: ' + name)
        require(navigation_cancelled(frame) == (name in ('cancelled', 'after_cancel')),
                'Unexpected cancellation label: ' + name)
        # The Cancel label is wider than Help. Test the ends of the label
        # away from the pointer, with the same pinned Qt font and geometry.
        for left, right in ((510, 518), (547, 554)):
            lit = any(frame.getpixel((x, y))[0] > 230 for x in range(left, right) for y in range(26, 39))
            require(lit == (name == 'loading'), 'Unexpected toolbar label: ' + name)
    loading = frames['loading']
    require([x for x in range(99, 117) if loading.getpixel((x, 571))[0] < 145] == [101, 105, 109],
            'Missing loading ellipsis')


def main():
    folder = ROOT / 'docs/reports/clarke_cancel_1228'
    files = {p.name: digest(p) for p in folder.iterdir() if p.name != 'manifest.json'}
    require(json.loads((folder / 'manifest.json').read_bytes()) == {'version': 1, 'files': files}, 'Manifest')
    report = json.loads((folder / 'report.json').read_bytes())
    previous = json.loads((folder.parent / 'clarke_navigation_1228/report.json').read_bytes())
    for key in ('inputs', 'disk', 'iso_sha256', 'system_manifest_sha256', 'build_id', 'qemu_version'):
        require(report[key] == previous[key], 'Reader or system changed: ' + key)
    require(report['status'] == 'passed_navigation_cancel' and report['cancel_navigation'], 'Wrong exercise')
    frames = {}
    for name in ('marked', 'loading', 'cancelled', 'after_cancel'):
        with Image.open(folder / (name + '.png')) as image:
            frames[name] = image.convert('RGB')
    check_frames(frames)
    serial = gzip.decompress((folder / 'guest.serial.log.gz').read_bytes())
    require(b'[qpa] interactium-window-destroyed input-thread-joined' in serial, 'Input thread still active')
    readers = re.findall(rb'\[loader\] started pid=(\d+) file=/PROBE\.ELF\r?\n', serial)
    require(len(readers) == 1 and b'[wait] pid=' + readers[0] + b' kind=exited code=0' in serial,
            'Unexpected reader exit')
    counts = re.findall(rb'\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)', serial)
    require([list(map(int, row)) for row in counts] ==
            [report['before'], report['with_display'], report['after_close'], report['after']]
            and report['before'] == report['after'] and report['with_display'] == report['after_close'],
            'Resources did not return to baseline')
    print('PASS ClarkE loading, cancellation, retained address, bookmark interaction and cleanup')


if __name__ == '__main__':
    main()
