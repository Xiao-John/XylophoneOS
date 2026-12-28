#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Compose mixed Latin and Han text in two Daybreak applications and verify the saved bytes."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from mobius_appearance_guest import bright_area, preferences, seed
from mobius_guest_frames import capture
from mobius_input_guest import MARK, PANEL, input_files
from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, editor_key, launched_apps, logout, press,
                                 pump, resources, send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import DEMO, NOTES, geometry, gesture, point, title
from xypm_format import load_json, require, sha_file
from xypm_image import Disk

SETTINGS = b'{"version":2,"scheme":"Daybreak"}'
NAME = '/xos-中文-2026.txt'
FIRST = 'XOS 你好世界 2026'
SECOND = 'Qt 6 中文'
TEXT = FIRST + '\n' + SECOND


def ink(image, window, left, top, right, bottom):
    x, y = window['x'], window['y']
    return sum(image.crop((x + left, y + top, x + right, y + bottom)).convert('L').histogram()[:142])


def first_line(image, editor):
    # DejaVu Sans at 22px, four full-width Han characters and four digits.
    # Inspect the interior of every Han cell. The old empty rectangles were
    # narrower than the glyphs, moving the final digits out of this region.
    regions = [(243, 295), *((303 + i * 22, 319 + i * 22) for i in range(4)), (428, 458)]
    return [ink(image, editor, left, 145, right, 182) for left, right in regions]


def exercise(guest, output, report, timeout):
    def frame(name, condition):
        pump(guest, .8)
        image = capture(guest.qmp, output, name, condition, timeout=60)
        report['frames'][name] = sha_file(output / (name + '.png'))
        print('PASS Daybreak scanout', name, flush=True)
        return image

    def line(text, start):
        marker = text.encode()
        guest.expect_any((marker + b'\n', marker + b'\r\n'), start=start, timeout=60)

    def key(code, modifier=None, expected=None):
        start = len(guest.output)
        press(guest, code, modifier)
        if expected:
            line(expected, start)
        return start

    def toggle(enabled):
        key('spc', 'ctrl', f'[qpa-pinyin] enabled={int(enabled)}')

    def latin(text):
        codes = {' ': 'spc', '.': 'dot', '/': 'slash', '-': 'minus'}
        for ch in text:
            key(codes.get(ch, ch.lower()), 'shift' if ch.isupper() else None)

    def spelling(letters, window, name):
        for count, ch in enumerate(letters, 1):
            start = key(ch)
            prefix = MARK + f'preedit bytes={count} '.encode()
            guest.expect(prefix, start=start, timeout=60)
        pos = guest.output.index(prefix, start) + len(MARK)
        guest.expect(b'\n', start=pos, timeout=15)
        match = re.match(PANEL, guest.output[pos:])
        require(match, 'damaged candidate geometry')
        size, choices, page, selected, x, y, w, h, cx, cy, cw, ch = map(int, match.groups())
        require(size == len(letters) and choices >= 5 and page == selected == 1 and
                0 <= x <= window['w'] - w and 0 <= y <= window['h'] - h and
                (y == cy + ch + 3 or y + h == cy - 4), 'candidate bar not at the caret')
        if name:
            report['panels'][name] = {'choices': choices, 'panel': [x, y, w, h], 'caret': [cx, cy, cw, ch]}
            left, top = window['x'] + x, window['y'] + y

            def visible(image):
                box = image.crop((left, top, left + w, top + h))
                colors = {rgb: count for count, rgb in box.getcolors(w * h)}
                return (title(image, window) and colors.get((34, 89, 184), 0) > 700 and
                        colors.get((248, 250, 255), 0) > w * 25)

            frame(name, visible)
        return window['x'] + x + 30, window['y'] + y + 39

    def save_and_open(value):
        size = len(value.encode())
        start = key('s', 'ctrl', 'EDITOR_STATUS Saved, synced and byte-verified')
        line(f'EDITOR_SAVE_OK bytes={size}', start)
        key('o', 'ctrl')
        key('ret', expected=f'EDITOR_OPEN_OK bytes={size}')

    def paper(im):
        return (title(im, editor) and bright_area(im, editor, (246, 215, 545, 317)) > 90
                and min(first_line(im, editor)) >= 24)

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
    begin = len(guest.output)
    send_bytes(guest, b'interactium-session /usr/bin/mobius-session.elf --mu1\r')
    dock = {app: point(guest, f'MU2_DOCK id={app} xy=', begin, timeout) for app in (NOTES, DEMO)}
    line('[mobius-settings] load scheme=Daybreak legacy=0 readonly=0', begin)
    line('[mobius-settings] publish scheme=1 initial=1 result=0', begin)
    frame('desktop', lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220)
    start = len(guest.output)
    gesture(guest, dock[NOTES])
    editor = geometry(guest, NOTES, 'editor', 'ready', start, timeout)
    document = point(guest, 'EDITOR_POINT document=', start)
    guest.expect(b'QT_EDITOR_READY', start=start, timeout=70)
    line('EDITOR_APPEARANCE scheme=1 modified=0', start)
    editor_key(guest)
    latin('XOS ')
    line('EDITOR_CHANGE characters=4', start)
    toggle(True)
    spelling('nihaoshijie', editor, 'sentence')
    key('spc', expected='[qpa-pinyin] commit characters=4')
    toggle(False)
    start = len(guest.output)
    latin(' 2026')
    line(f'EDITOR_CHANGE characters={len(FIRST)}', start)
    key('o', 'ctrl')
    latin('/xos-')
    toggle(True)
    spelling('zhongwen', editor, 'path')
    key('1', expected='[qpa-pinyin] commit characters=2')
    toggle(False)
    latin('-2026.txt')
    save_and_open(FIRST)
    opened = frame('reopened', paper)
    report['reopened_ink'] = first_line(opened, editor)
    key('end')
    toggle(True)
    spelling('shijie', editor, None)
    start = len(guest.output)
    gesture(guest, dock[DEMO])
    counter = geometry(guest, DEMO, 'counter', 'ready', start, timeout)
    quick = geometry(guest, DEMO, 'quick_note', 'ready', start, timeout)
    line('DEMO_APPEARANCE scheme=1', start)
    line('[qpa-pinyin] reset characters=0', start)
    require(MARK + b'commit' not in guest.output[start:], 'application switch committed preedit')
    frame('demo', lambda im: title(im, quick) and title(im, counter)
          and bright_area(im, quick, (45, 45, 210, 139)) > 45)
    gesture(guest, (quick['x'] + 150, quick['y'] + 76))
    latin('Qt 6 ')
    toggle(True)
    click = spelling('zhongwen', quick, 'quick_candidates')
    start = len(guest.output)
    gesture(guest, click)
    line('[qpa-pinyin] commit characters=2', start)
    frame('quick_commit', lambda im: title(im, quick) and ink(im, quick, 24, 68, 55, 86) > 25
          and ink(im, quick, 61, 68, 92, 86) > 30)
    key('a', 'ctrl')
    key('c', 'ctrl', f'[qpa-clipboard] copied bytes={len(SECOND.encode())}')
    start = len(guest.output)
    gesture(guest, (counter['close_x'], counter['close_y']))
    geometry(guest, DEMO, 'counter', 'closed', start)
    close(quick, DEMO)
    frame('source_exited', lambda im: paper(im) and not title(im, quick))
    gesture(guest, document)
    key('end')
    key('ret', expected=f'EDITOR_CHANGE characters={len(FIRST) + 1}')
    start = key('v', 'ctrl', f'[qpa-clipboard] pasted bytes={len(SECOND.encode())}')
    line(f'EDITOR_CHANGE characters={len(TEXT)}', start)
    save_and_open(TEXT)
    final = frame('mixed', lambda im: paper(im) and ink(im, editor, 246, 183, 272, 215) > 24
                  and ink(im, editor, 282, 183, 313, 215) > 35)
    report['mixed_ink'] = first_line(final, editor)
    close(editor, NOTES)
    report['apps'] = launched_apps(guest.output[begin:])
    require([a['id'] for a in report['apps']] == [NOTES, DEMO] and
            len({a['pid'] for a in report['apps']}) == 2 and
            guest.output[begin:].count(b'MU1_APP_ENDED') == 2 and
            guest.output[begin:].count(MARK + b'commit') == 3, 'application lifetime or commit count')
    gesture(guest, (12, 530))
    pump(guest, .8)
    logout(guest, len(guest.output), 0)
    report['after_logout'] = resources(guest)
    require(report['after_logout'] == report['with_graphics'], 'session resource drift')
    counters = command(guest, 'interactium-resources', b'[mobius-resources]')
    for name in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
        require(re.search(rb'\b' + name.encode() + rb'=0/\d+', counters), 'outstanding ' + name)
    stop_graphics(guest, *services)
    command(guest, 'sync', b'[files] sync=ok', timeout=60)
    report['after_services'] = resources(guest)
    require(report['baseline'] == report['after_services'], 'graphics resources did not recover')


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ('system', 'build', 'profile', 'packages', 'installed-disk', 'product-source', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--load-timeout', type=int, default=900)
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    image = args.system / 'xos-install.iso'
    manifest = args.system / 'manifest.json'
    metadata = load_json(manifest)
    require(sha_file(image) == metadata['artifacts'][image.name]['sha256'], 'wrong XOS ISO')
    packages = dict(zip(PRODUCTS, (args.packages / (name + '.xpk') for name in ('mobius', 'notes', 'qt_demo'))))
    elfs = {'/' + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    sources = input_files(args.build, elfs, args.product_source)
    for path in elfs.values():
        commands = load_json(path.with_suffix('.receipt.json'))['commands']
        require(any('-DXOS_SESSION_APPEARANCE=ON' in command for command in commands), 'missing appearance option')
    drivers = [Path(__file__).with_name(f'{stem}.py') for stem in
               ('mobius_input_daybreak_guest', 'mobius_input_guest', 'mobius_appearance_guest',
                'mobius_mu1_qt_guest', 'mobius_mu2_qt_guest', 'mobius_guest_frames', 'mobius_mu1_product_disk',
                'desktop_product_packages', 'boot_smoke', 'graphics_guest', 'process_smoke', 'task_smoke')]
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix('.receipt.json') for p in elfs.values()), *drivers, *sources.values()]
    frozen = {path: sha_file(path) for path in inputs}
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'system_build_id': metadata['build_id'], 'iso_sha256': frozen[image],
              'manifest_sha256': frozen[manifest], 'driver_sha256': {p.name: frozen[p] for p in drivers},
              'profile_sha256': frozen[args.profile], 'source_disk_sha256': frozen[args.installed_disk],
              'pinyin_manifest_sha256': frozen[args.build / 'pinyin_inputs/manifest.json'],
              'path': NAME, 'text': TEXT, 'frames': {}, 'panels': {}}
    try:
        with TemporaryDirectory(dir=output) as tmp:
            disk = Path(tmp) / 'work.img'
            if sys.platform != 'darwin' or subprocess.run(['/bin/cp', '-c', args.installed_disk, disk]).returncode:
                shutil.copyfile(args.installed_disk, disk)
            profile = load_json(args.profile)
            report['installed'] = verify_product_disk(disk, profile, packages, elfs)
            with Disk(disk, tmp, True) as fs:
                require(fs.info(NAME) is None, 'test document already exists')
            seed(disk, tmp, SETTINGS)
            guest = Guest(image, 'mu6mix', work_disk=disk, log_dir=output)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, output, report, args.load_timeout)
            finally:
                guest.close()
                report['serial_sha256'] = sha_file(output / 'mu6mix_serial.log')
            with Disk(disk, tmp, True) as fs:
                saved = fs.export(NAME)
                require(saved.read_bytes() == TEXT.encode(), 'mixed document differs on disk')
                report['saved_sha256'] = sha_file(saved)
                settings = fs.export(preferences)
                require(settings.read_bytes() == SETTINGS, 'Daybreak settings changed during input')
                report['settings_sha256'] = sha_file(settings)
            require(report['installed'] == verify_product_disk(disk, profile, packages, elfs), 'product changed')
        require(all(sha_file(p) == digest for p, digest in frozen.items()), 'qualification input changed')
        report['status'] = 'passed'
        print('PASS Daybreak PinyinIME, mixed text, filename, clipboard, preferences, disk and resource recovery')
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n')


if __name__ == '__main__':
    main()
