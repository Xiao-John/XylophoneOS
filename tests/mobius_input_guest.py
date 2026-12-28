#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Enter and persist Chinese with a physical keyboard and pointer in installed Qt apps."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from mobius_guest_frames import capture
from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, editor_key, launched_apps, logout, press,
                                 pump, resources, send_bytes, start_graphics, stop_graphics)
from mobius_mu2_qt_guest import DEMO, NOTES, geometry, gesture, point, title
from xypm_format import load_json, require, sha_file
from xypm_image import Disk

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / 'src/ports/qt6/input_method'
sys.path.insert(0, str(PORT))
from prepare_inputs import verify_inputs, prepared_names

NAME = '/中文.txt'
TEXT = '你好世界妮'
PASTED = '世界'
MARK = b'[qpa-pinyin] '
PANEL = (rb'preedit bytes=(\d+) choices=(\d+) page=(\d+) selected=(\d+) '
         rb'panel=(\d+),(\d+),(\d+),(\d+) caret=(-?\d+),(-?\d+),(\d+),(\d+)\r?\n')


def text_pixels(image, editor, characters=5):
    # The first paragraph uses 22 px type. A run of missing-glyph
    # rectangles is bright too, but has a shorter advance and repeats
    # the same empty centers. Inspect separate glyph interiors.
    x, y = editor['x'], editor['y']
    cells = []
    ink = []
    for column in range(characters):
        left = x + 242 + 22 * column
        region = image.crop((left + 3, y + 146, left + 19, y + 183)).convert('L')
        mask = region.point(lambda value: 255 if value > 135 else 0)
        ink.append(mask.histogram()[255])
        cells.append(mask.tobytes())
    # The UTF-8 path is shown in 12 px type. Its suffix extends past
    # the measured end of the missing-glyph rendering of /中文.txt.
    suffix = image.crop((x + 285, y + 56, x + 300, y + 74)).convert('L')
    return {'body_ink': ink, 'distinct_first_five': len(set(cells[:5])),
            'path_suffix_ink': sum(suffix.histogram()[130:])}


def text_visible(image, editor, characters=5):
    pixels = text_pixels(image, editor, characters)
    return (title(image, editor) and min(pixels['body_ink']) >= 24 and
            pixels['distinct_first_five'] == 5 and pixels['path_suffix_ink'] > 3)


def exercise(guest, folder, report, timeout):
    def frame(name, condition):
        pump(guest, .6)
        image = capture(guest.qmp, folder, name, condition, timeout=75)
        report['frames'][name] = sha_file(folder / (name + '.png'))
        print('PASS scanout', name, flush=True)
        return image

    def line(expected, start):
        needle = expected.encode()
        guest.expect_any((needle + b'\n', needle + b'\r\n'), start=start, timeout=65)

    def key(code, expected='', modifier=None):
        start = len(guest.output)
        press(guest, code, modifier)
        if expected:
            line(expected, start)
        return start

    def toggle(on):
        key('spc', f'[qpa-pinyin] enabled={int(on)}', 'ctrl')

    def candidates(start, size, page, window, name=None):
        prefix = MARK + f'preedit bytes={size} '.encode()
        guest.expect(prefix, start=start, timeout=60)
        pos = guest.output.index(prefix, start) + len(MARK)
        guest.expect(b'\n', start=pos, timeout=15)
        match = re.match(PANEL, guest.output[pos:])
        require(match, 'invalid candidate geometry')
        count, choices, actual, selected, x, y, w, h, cx, cy, cw, ch = map(int, match.groups())
        require(count == size and choices >= 5 * page and actual == page and selected == 1,
                'wrong candidate set')
        require(0 <= x <= window['w'] - w and 0 <= y <= window['h'] - h and
                w == min(window['w'], 430) and h == 59 and ch > 0 and
                (y == cy + ch + 3 or y + h == cy - 4), 'candidate bar misplaced')
        if name:
            report['panels'][name] = {'choices': choices, 'page': page,
                                      'panel': [x, y, w, h], 'caret': [cx, cy, cw, ch],
                                      'owner': [window[k] for k in ('x', 'y', 'w', 'h')]}
            left, top = window['x'] + x, window['y'] + y

            def visible(im):
                box = im.crop((left, top, left + w, top + h))
                colors = {rgb: n for n, rgb in box.getcolors(w * h)}
                return (title(im, window) and colors.get((34, 89, 184), 0) > 700 and
                        colors.get((248, 250, 255), 0) > w * 25 and
                        sum(box.crop((6, 3, w - 5, 24)).convert('L').histogram()[:150]) > 35)

            frame(name, visible)
        return window['x'] + x + 30, window['y'] + y + 39

    def spell(word, window, name=None):
        # Wait for each key's preedit so a slow machine cannot coalesce a
        # spelling with its following selection or pointer event.
        for count, letter in enumerate(word, 1):
            start = key(letter)
            guest.expect(MARK + f'preedit bytes={count} '.encode(), start=start, timeout=60)
        return candidates(start, len(word), 1, window, name)

    def close(window, app):
        start = len(guest.output)
        gesture(guest, (window['close_x'], window['close_y']))
        guest.expect(f'MU2_EXIT id={app} outcome=1'.encode(), start=start, timeout=90)
        guest.expect(b'outcome=1 code=0', start=start, timeout=60)

    def saved(text):
        start = key('s', 'EDITOR_STATUS Saved, synced and byte-verified', 'ctrl')
        require(f'EDITOR_SAVE_OK bytes={len(text.encode())}'.encode() in guest.output[start:],
                'incorrect saved length')

    guest.expect(b'xos64> ', timeout=95)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=95)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'xsh> ')
    report['baseline'] = resources(guest)
    services = start_graphics(guest)
    report['with_graphics'] = resources(guest)
    begin = len(guest.output)
    send_bytes(guest, b'interactium-session /usr/bin/mobius-session.elf --mu1\r')
    dock = {app: point(guest, f'MU2_DOCK id={app} xy=', begin, timeout) for app in (NOTES, DEMO)}
    frame('desktop', lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220
          and im.getpixel((250, 170)) != im.getpixel((400, 350)))
    start = len(guest.output)
    gesture(guest, dock[NOTES])
    editor = geometry(guest, NOTES, 'editor', 'ready', start, timeout)
    document = point(guest, 'EDITOR_POINT document=', start)
    guest.expect(b'QT_EDITOR_READY', start=start, timeout=60)
    editor_key(guest)
    toggle(True)
    start = len(guest.output)
    spell('nihao', editor, 'preedit')
    key('esc', '[qpa-pinyin] escape characters=0')
    require(not any(marker in guest.output[start:] for marker in
                    (b'EDITOR_UNSAVED_GUARD', b'EDITOR_CHANGE', MARK + b'commit', b'MU1_APP_ENDED')),
            'Escape affected editor')
    spell('nihaoshijie', editor, 'sentence')
    start = key('spc', '[qpa-pinyin] commit characters=4')
    line('EDITOR_CHANGE characters=4', start)
    spell('ni', editor)
    candidates(key('pgdn'), 2, 2, editor, 'second_page')
    start = key('2', '[qpa-pinyin] commit characters=1')
    line('EDITOR_CHANGE characters=5', start)
    key('o', modifier='ctrl')
    key('slash')
    spell('zhongwen', editor, 'path')
    key('spc', '[qpa-pinyin] commit characters=2')
    toggle(False)
    for code in ('dot', 't', 'x', 't'):
        key(code)
    saved(TEXT)
    key('ret', f'EDITOR_OPEN_OK bytes={len(TEXT.encode())}')
    opened = frame('reopened', lambda im: text_visible(im, editor))
    report['reopened_pixels'] = text_pixels(opened, editor)
    key('a', 'EDITOR_SELECTION start=0 end=5', 'ctrl')
    key('end')
    toggle(True)
    spell('shijie', editor)
    start = len(guest.output)
    gesture(guest, dock[DEMO])
    counter = geometry(guest, DEMO, 'counter', 'ready', start, timeout)
    quick = geometry(guest, DEMO, 'quick_note', 'ready', start, timeout)
    frame('demo', lambda im: title(im, counter) and title(im, quick))
    require(re.search(rb'\[qpa-pinyin\] (focus|reset) characters=0', guest.output[start:])
            and MARK + b'commit' not in guest.output[start:], 'focus switch did not cancel composition')
    gesture(guest, (quick['x'] + 150, quick['y'] + 76))
    toggle(True)
    candidate = spell('shijie', quick, 'quick_preedit')
    start = len(guest.output)
    gesture(guest, candidate)
    line('[qpa-pinyin] commit characters=2', start)
    x, y = quick['x'], quick['y']
    frame('quick_commit', lambda im: title(im, quick) and
          sum(im.crop((x + 24, y + 68, x + 54, y + 86)).convert('L').histogram()[150:]) > 40 and
          sum(im.crop((x + 45, y + 68, x + 53, y + 86)).convert('L').histogram()[135:]) > 8)
    key('a', modifier='ctrl')
    key('c', f'[qpa-clipboard] copied bytes={len(PASTED.encode())}', 'ctrl')
    start = len(guest.output)
    gesture(guest, (counter['close_x'], counter['close_y']))
    geometry(guest, DEMO, 'counter', 'closed', start)
    close(quick, DEMO)
    frame('source_exited', lambda im: text_visible(im, editor) and not title(im, quick))
    gesture(guest, document)
    key('end')
    start = key('v', f'[qpa-clipboard] pasted bytes={len(PASTED.encode())}', 'ctrl')
    line('EDITOR_CHANGE characters=7', start)
    saved(TEXT + PASTED)
    persisted = frame('saved', lambda im: text_visible(im, editor, 7))
    report['saved_pixels'] = text_pixels(persisted, editor, 7)
    close(editor, NOTES)
    report['apps'] = launched_apps(guest.output[begin:])
    require([a['id'] for a in report['apps']] == [NOTES, DEMO] and
            len(set(a['pid'] for a in report['apps'])) == 2, 'incorrect application set')
    require(guest.output[begin:].count(b'MU1_SESSION_STARTED') == 1 and
            guest.output[begin:].count(b'MU1_APP_ENDED') == 2, 'wrong application lifetime')
    require(guest.output.count(MARK + b'commit') == 4 and
            b'XOS PinyinIME dictionary unavailable' not in guest.output, 'unexpected IME result')
    gesture(guest, (36, 534))
    pump(guest, .7)
    logout(guest, len(guest.output), 0)
    report['after_logout'] = resources(guest)
    require(report['with_graphics'] == report['after_logout'], 'session resource drift')
    counters = command(guest, 'interactium-resources', b'[mobius-resources]')
    for name in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
        require(re.search(rb'\b' + name.encode() + rb'=0/\d+', counters), 'outstanding ' + name)
    stop_graphics(guest, *services)
    command(guest, 'sync', b'[files] sync=ok', timeout=45)
    report['after_services'] = resources(guest)
    require(report['baseline'] == report['after_services'], 'graphics resources did not recover')


def input_files(build, elfs, product_source=None):
    prepared = build / 'pinyin_inputs'
    verify_inputs(prepared)
    expected = {f'/pinyin_inputs/{name}': prepared / name for name in prepared_names | {'manifest.json'}}
    if product_source is None:
        # Local (non-relocatable) receipts record the frozen source root, which
        # may differ from the checkout running the driver and the boot image.
        receipt = load_json(elfs['/usr/bin/notes.elf'].with_suffix('.receipt.json'))
        suffix = '/src/ports/qt6/input_method/pinyin_context.cpp'
        names = [name for name in receipt['inputs'] if name.endswith(suffix)]
        require(len(names) == 1 and Path(names[0]).is_absolute(), 'supply --product-source for this receipt')
        product_source = Path(names[0][:-len(suffix)])
    for location in ('input_method/pinyin_context.cpp', 'input_method/pinyin_context.hpp',
                     'input_method/pinyin.cmake', 'input_method/candidate_bar.hpp',
                     'input_method/source_lock.json', 'input_method/prepare_inputs.py', 'qpa/qxos.cpp',
                     'editor/main.cpp', 'editor/safe_file.hpp', 'aurora/interactium_showcase.cpp'):
        expected['/src/ports/qt6/' + location] = product_source / 'src/ports/qt6' / location
    for app in ('notes', 'qt_demo'):
        receipt = load_json(elfs[f'/usr/bin/{app}.elf'].with_suffix('.receipt.json'))
        require(any(arg.startswith('-DXOS_PINYIN_INPUTS=') for cmd in receipt['commands'] for arg in cmd),
                'PinyinIME build option missing')
        for tail, file in expected.items():
            matches = [digest for name, digest in receipt['inputs'].items() if name.endswith(tail)]
            require(matches == [sha_file(file)], 'input binding differs for ' + tail)
    return expected


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ('system', 'build', 'profile', 'packages', 'installed-disk', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--load-timeout', type=int, default=600)
    parser.add_argument('--product-source', type=Path, help='frozen application source root')
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    image = args.system / 'xos-install.iso'
    manifest = args.system / 'manifest.json'
    metadata = load_json(manifest)
    require(sha_file(image) == metadata['artifacts'][image.name]['sha256'], 'wrong XOS ISO')
    packages = dict(zip(PRODUCTS, (args.packages / (name + '.xpk') for name in ('mobius', 'notes', 'qt_demo'))))
    elfs = {'/' + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    sources = input_files(args.build, elfs, args.product_source)
    drivers = [Path(__file__).with_name(f'{stem}.py') for stem in
               ('mobius_input_guest', 'mobius_mu1_qt_guest', 'mobius_mu2_qt_guest',
                'mobius_guest_frames', 'mobius_mu1_product_disk', 'desktop_product_packages',
                'boot_smoke', 'graphics_guest', 'process_smoke', 'task_smoke')]
    drivers += [ROOT / 'scripts' / f'{stem}.py' for stem in
                ('run_qemu', 'xypm_format', 'xypm_image', 'mobius_build_receipt')]
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix('.receipt.json') for p in elfs.values()), *drivers, *sources.values()]
    frozen = {path: sha_file(path) for path in inputs}
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'system_build_id': metadata['build_id'], 'iso_sha256': frozen[image],
              'manifest_sha256': frozen[manifest], 'runner_sha256': frozen[Path(__file__)], 'cpus': args.cpus,
              'driver_sha256': {p.name: frozen[p] for p in drivers},
              'profile_sha256': frozen[args.profile], 'source_disk_sha256': frozen[args.installed_disk],
              'input_sha256': {name: frozen[p] for name, p in sorted(sources.items())},
              'path': NAME, 'text': TEXT + PASTED, 'frames': {}, 'panels': {}}
    try:
        with TemporaryDirectory(dir=output) as tmp:
            disk = Path(tmp) / 'work.img'
            shutil.copyfile(args.installed_disk, disk)
            profile = load_json(args.profile)
            report['installed'] = verify_product_disk(disk, profile, packages, elfs)
            with Disk(disk, tmp, True) as fs:
                require(fs.info(NAME) is None, 'test file already exists')
            guest = Guest(image, 'mu6input', work_disk=disk, log_dir=output, cpus=args.cpus)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, output, report, args.load_timeout)
            finally:
                guest.close()
                report['serial_sha256'] = sha_file(output / 'mu6input_serial.log')
            with Disk(disk, tmp, True) as fs:
                saved = fs.export(NAME)
                require(saved.read_bytes() == (TEXT + PASTED).encode(), 'round trip bytes differ')
                report['saved_sha256'] = sha_file(saved)
            require(report['installed'] == verify_product_disk(disk, profile, packages, elfs), 'product changed')
        require(all(sha_file(p) == digest for p, digest in frozen.items()), 'qualification input changed')
        report['status'] = 'passed'
        print('PASS Chinese input in Notes, UTF-8 path, Quick note, clipboard, disk and resource recovery')
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n')


if __name__ == '__main__':
    main()
