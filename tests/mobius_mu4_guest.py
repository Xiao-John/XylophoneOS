#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exchange UTF-8 between two installed Qt processes using real desktop shortcuts."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory

from mobius_guest_frames import capture
from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, editor_key, launched_apps, logout, press,
                                 pump, resources, send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import DEMO, NOTES, geometry, gesture, point, title
from xypm_format import load_json, require, sha_file
from xypm_image import Disk


def exercise(guest, folder, report, timeout, sample):
    size = len(sample.encode())
    units = len(sample.encode('utf-16le')) // 2

    def frame(name, condition):
        pump(guest, .65)
        image = capture(guest.qmp, folder, name, condition, timeout=60)
        report['frames'][name] = sha_file(folder / (name + '.png'))
        print('PASS scanout', name, flush=True)
        return image

    def ink(im, window, box):
        # A title or a blinking insertion cursor can arrive one frame before
        # the contents. Test the actual text rectangle on these dark surfaces.
        left, top, right, bottom = box
        x, y = window['x'], window['y']
        rect = (x + left, y + top, x + right, y + bottom)
        return sum(im.crop(rect).convert('L').histogram()[202:])

    def shortcut(key, expected):
        start = len(guest.output)
        press(guest, key, 'ctrl')
        expected = expected.encode()
        guest.expect_any((expected + b'\n', expected + b'\r\n'), start=start, timeout=60)
        return start

    def clipboard(key, expected):
        verb = 'copied' if key == 'c' else 'pasted'
        start = shortcut(key, f'[qpa-clipboard] {verb} bytes={expected}')
        report['transfers'].append([verb, expected])
        print('PASS', verb, expected, flush=True)
        return start

    def close(window, app):
        start = len(guest.output)
        gesture(guest, (window['close_x'], window['close_y']))
        guest.expect(f'MU2_EXIT id={app} outcome=1'.encode(), start=start, timeout=90)
        guest.expect(b'outcome=1 code=0', start=start, timeout=60)

    guest.expect(b'xos64> ', timeout=90)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=90)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'xsh> ')
    report['baseline'] = resources(guest)
    services = start_graphics(guest)
    report['with_graphics'] = resources(guest)
    # Keep both services running across logout. Rebooting would miss leakage
    # between successive sessions of the same compositor.
    for serial in (1, 2):
        begin = len(guest.output)
        send_bytes(guest, b'interactium-session /usr/bin/mobius-session.elf --mu1\r')
        dock = {app: point(guest, f'MU2_DOCK id={app} xy=', begin, timeout) for app in (NOTES, DEMO)}
        frame(f'desktop_{serial}', lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220
              and im.getpixel((250, 170)) != im.getpixel((400, 350)))
        start = len(guest.output)
        gesture(guest, dock[NOTES])
        editor = geometry(guest, NOTES, 'editor', 'ready', start, timeout)
        document = point(guest, 'EDITOR_POINT document=', start)
        guest.expect(b'QT_EDITOR_READY', start=start, timeout=60)
        editor_key(guest)
        if serial == 1:
            start = len(guest.output)
            press(guest, 'o', 'ctrl')
            for key in ('slash', 'c', 'l', 'i', 'p', 'dot', 't', 'x', 't', 'ret'):
                press(guest, key)
            guest.expect(f'EDITOR_OPEN_OK bytes={size}'.encode(), start=start, timeout=60)
            paper = (242, 147, 425, 176)
            frame('source', lambda im: title(im, editor) and ink(im, editor, paper) > 95)
            selection = f'EDITOR_SELECTION start=0 end={units}'
            shortcut('a', selection)
            clipboard('c', size)
            start = len(guest.output)
            gesture(guest, dock[DEMO])
            counter = geometry(guest, DEMO, 'counter', 'ready', start, timeout)
            quick = geometry(guest, DEMO, 'quick_note', 'ready', start, timeout)
            field = (23, 68, 249, 86)
            frame('demo', lambda im: title(im, counter) and title(im, quick)
                  and ink(im, quick, field) < 60)
            gesture(guest, (quick['x'] + 150, quick['y'] + 76))
            clipboard('v', size)
            press(guest, 'end')
            press(guest, 'x')
            frame('quick_note', lambda im: title(im, quick) and ink(im, quick, field) > 95)
            press(guest, 'a', 'ctrl')
            clipboard('c', size + 1)
            start = len(guest.output)
            gesture(guest, (counter['close_x'], counter['close_y']))
            geometry(guest, DEMO, 'counter', 'closed', start)
            close(quick, DEMO)
            frame('source_exited', lambda im: title(im, editor) and not title(im, quick))
            gesture(guest, document)
            shortcut('a', selection)
            start = clipboard('v', size + 1)
            guest.expect(f'EDITOR_CHANGE characters={units + 1}'.encode(), start=start, timeout=60)
            start = shortcut('s', 'EDITOR_STATUS Saved, synced and byte-verified')
            require(f'EDITOR_SAVE_OK bytes={size + 1}'.encode() in guest.output[start:], 'wrong saved size')
            frame('saved', lambda im: title(im, editor) and not title(im, counter)
                  and ink(im, editor, paper) > 95)
        else:
            start = clipboard('v', 0)
            editor_key(guest)
            require(b'EDITOR_CHANGE' not in guest.output[start:], 'new session pasted data')
            frame('cleared', lambda im: title(im, editor) and ink(im, editor, paper) < 60)
        close(editor, NOTES)
        launches = launched_apps(guest.output[begin:])
        require([item['id'] for item in launches] == ([NOTES, DEMO] if serial == 1 else [NOTES])
                and len(set(item['pid'] for item in launches)) == len(launches), 'wrong application set')
        require(guest.output[begin:].count(b'MU1_SESSION_STARTED') == 1 and
                guest.output[begin:].count(b'MU1_APP_ENDED') == len(launches), 'wrong session lifetime')
        gesture(guest, (36, 534))
        pump(guest, .7)
        logout(guest, len(guest.output), 0)
        after = resources(guest)
        report['sessions'].append({'apps': launches, 'after_logout': after})
        require(after == report['with_graphics'], 'session resource drift')
        counters = command(guest, 'interactium-resources', b'[mobius-resources]')
        for name in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
            require(re.search(rb'\b' + name.encode() + rb'=0/\d+', counters), 'outstanding ' + name)
    require(b'XOS QPA: clipboard' not in guest.output, 'clipboard error')
    stop_graphics(guest, *services)
    command(guest, 'sync', b'[files] sync=ok', timeout=45)
    report['after_services'] = resources(guest)
    require(report['baseline'] == report['after_services'], 'graphics resources did not recover')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'build', 'profile', 'packages', 'installed-disk', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--load-timeout', type=int, default=600)
    parser.add_argument('--split-utf8', action='store_true', help='split a Greek letter across two IPC frames')
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    image = args.system / 'xos-install.iso'
    manifest = args.system / 'manifest.json'
    metadata = load_json(manifest)
    require(sha_file(image) == metadata['artifacts'][image.name]['sha256'], 'wrong XOS ISO')
    packages = dict(zip(PRODUCTS, (args.packages / (name + '.xpk') for name in ('mobius', 'notes', 'qt_demo'))))
    elfs = {'/' + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    drivers = [Path(__file__).with_name(f'{stem}.py') for stem in
               ('mobius_mu4_guest', 'mobius_mu1_qt_guest', 'mobius_mu2_qt_guest',
                'mobius_guest_frames', 'mobius_mu1_product_disk')]
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix('.receipt.json') for p in elfs.values()), *drivers]
    frozen = {path: sha_file(path) for path in inputs}
    sample = ('a' * 4031 + 'λ ' if args.split_utf8 else '') + 'Café λ αβ'
    report = {'status': 'failed', 'system_build_id': metadata['build_id'], 'iso_sha256': frozen[image],
              'manifest_sha256': frozen[manifest], 'runner_sha256': frozen[Path(__file__)], 'cpus': args.cpus,
              'driver_sha256': {p.name: frozen[p] for p in drivers},
              'profile_sha256': frozen[args.profile], 'source_disk_sha256': frozen[args.installed_disk],
              'input_sha256': hashlib.sha256(sample.encode()).hexdigest(), 'split_utf8': args.split_utf8,
              'frames': {}, 'transfers': [], 'sessions': []}
    try:
        with TemporaryDirectory(dir=output) as tmp:
            disk = Path(tmp) / 'work.img'
            shutil.copyfile(args.installed_disk, disk)
            profile = load_json(args.profile)
            report['installed'] = verify_product_disk(disk, profile, packages, elfs)
            local = Path(tmp) / 'sample'
            local.write_bytes(sample.encode())
            with Disk(disk, tmp) as fs:
                require(fs.info('/clip.txt') is None, 'fixture already exists')
                fs.command('import', '/clip.txt', local)
                fs.command('sync')
            guest = Guest(image, 'mu4', work_disk=disk, log_dir=output, cpus=args.cpus)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, output, report, args.load_timeout, sample)
            finally:
                guest.close()
                report['serial_sha256'] = sha_file(output / 'mu4_serial.log')
            with Disk(disk, tmp, True) as fs:
                saved = fs.export('/clip.txt')
                require(saved.read_bytes() == (sample + 'x').encode(), 'round trip bytes differ')
                report['saved_sha256'] = sha_file(saved)
            require(report['installed'] == verify_product_disk(disk, profile, packages, elfs), 'product changed')
        require(all(sha_file(p) == digest for p, digest in frozen.items()), 'qualification input changed')
        report['status'] = 'passed'
        print('PASS Notes and Quick note, source exit, disk bytes, logout, same-service clearing and recovery')
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
