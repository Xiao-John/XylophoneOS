#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Operate the resident Dock, two packaged Qt applications and their windows in XOS."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory
import time

from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import (Guest, command, editor_key, launched_apps, logout, press, pump,
                                 resources, send_bytes, start_graphics, stop_graphics)
from mobius_guest_frames import capture
from xypm_format import load_json, require, sha_file

NOTES = 'xos.notes'
DEMO = 'friends.qt_demo'
TEAL = (110, 214, 210)


def point(guest, prefix, start, timeout=60):
    prefix = prefix.encode()
    guest.expect(prefix, start=start, timeout=timeout)
    pos = guest.output.index(prefix, start)
    guest.expect(b'\n', start=pos, timeout=10)
    match = re.match(re.escape(prefix) + rb'(\d+),(\d+)\r?\n', guest.output[pos:])
    require(match, 'missing or damaged position ' + str(guest.output[pos:pos + 96]))
    x, y = map(int, match.groups())
    require(0 <= x < 800 and 0 <= y < 600, 'position outside the desktop')
    return x, y


def geometry(guest, app, name, event, start, timeout=60):
    prefix = f'MU2_WINDOW app={app} window={name} event={event} '.encode()
    guest.expect(prefix, start=start, timeout=timeout)
    pos = guest.output.index(prefix, start) + len(prefix)
    guest.expect(b'\n', start=pos, timeout=15)
    fields = guest.output[pos:guest.output.index(b'\n', pos)].decode().split()
    result = {key: int(value) for key, value in (field.split('=') for field in fields)}
    require(result['x'] >= 0 and result['y'] >= 0 and result['x'] + result['w'] <= 800 and
            result['y'] + result['h'] <= 544, 'window covers the Dock')
    for control in ('drag', 'resize', 'close'):
        require(result['x'] <= result[control + '_x'] < result['x'] + result['w'] and
                result['y'] <= result[control + '_y'] < result['y'] + result['h'], 'window control clipped')
    return result


def title(image, window):
    return image.getpixel((window['x'] + 15, window['y'] + 15)) == TEAL


def relative(guest, dx, dy):
    guest.qmp('input-send-event', {'events': [
        {'type': 'rel', 'data': {'axis': axis, 'value': delta}}
        for axis, delta in (('x', dx), ('y', dy))]})
    pump(guest, .05)


def gesture(guest, at, button='left', travel=None):
    # Clamp first. No application event, alternate window API or virtual focus injection.
    x, y = at
    for _ in range(9):
        relative(guest, -100, -100)
    for offset in range(0, max(x, y), 80):
        relative(guest, min(80, max(0, x - offset)), min(80, max(0, y - offset)))
    pump(guest, .25)
    for down in (True, False):
        guest.qmp('input-send-event', {'events': [
            {'type': 'btn', 'data': {'button': button, 'down': down}}]})
        pump(guest, .2)
        if down and travel:
            relative(guest, *travel)
            pump(guest, .4)


def exercise(guest, folder, report, load_timeout):
    def frame(stage, condition):
        pump(guest, .5)
        result = capture(guest.qmp, folder, stage, condition, timeout=40)
        report['frames'][stage] = sha_file(folder / (stage + '.png'))
        print('PASS scanout', stage, flush=True)
        return result

    def menu(app, action):
        start = len(guest.output)
        gesture(guest, dock[app], 'right')
        at = point(guest, f'MU2_MENU id={app} action={action} xy=', start)
        guest.expect(b'active=1 popup=1', start=start, timeout=45)
        pump(guest, .65)
        return at

    def managed(action, start):
        guest.expect(f' action={action} result='.encode(), start=start, timeout=60)
        guest.expect(b'\n', start=guest.output.index(f' action={action} result='.encode(), start), timeout=15)
        match = re.search(rb'MU2_ACTION id=xos\.notes object=(\d+) action=' + str(action).encode() +
                          rb' result=0\r?\n', guest.output[start:])
        require(match, 'wrong management result')
        obj = int(match[1])
        require(report.setdefault('editor_object', obj) == obj, 'editor window identity changed')
        report['actions'].append(action)
        return obj

    def editor_gesture(window, control, travel, event):
        start = len(guest.output)
        gesture(guest, (window[control + '_x'], window[control + '_y']), travel=travel)
        return geometry(guest, NOTES, 'editor', event, start)

    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'xsh> ')
    report['baseline'] = resources(guest)
    services = start_graphics(guest)
    report['with_graphics'] = resources(guest)
    begin = len(guest.output)
    start_time = time.monotonic()
    send_bytes(guest, b'interactium-session /usr/bin/mobius-session.elf --mu1\r')
    dock = {app: point(guest, f'MU2_DOCK id={app} xy=', begin, load_timeout) for app in (NOTES, DEMO)}
    report['dock'] = dock
    require(dock[NOTES] != dock[DEMO], 'Dock applications overlap')
    initial = frame('desktop', lambda im: im.size == (800, 600) and im.getpixel((337, 572))[2] > 220 and
                    im.getpixel((250, 170)) != im.getpixel((400, 350)))
    report['desktop_wall_s'] = round(time.monotonic() - start_time, 3)

    start = len(guest.output)
    gesture(guest, dock[DEMO])
    counter = geometry(guest, DEMO, 'counter', 'ready', start, load_timeout)
    quick = geometry(guest, DEMO, 'quick_note', 'ready', start, load_timeout)
    frame('demo', lambda im: title(im, counter) and title(im, quick))
    # Open a real popup above the first two windows while the controller loads
    # a third. It must close when the new process takes focus.
    start = len(guest.output)
    gesture(guest, dock[NOTES])
    guest.expect(b'MU2_NOTICE Opening Aurora Notes', start=start, timeout=60)
    at = menu(DEMO, 2)
    popup = frame('window_menu', lambda im: min(im.getpixel((at[0] - 69, at[1]))) > 150)
    editor = geometry(guest, NOTES, 'editor', 'ready', start, load_timeout)
    guest.expect(b'QT_EDITOR_READY', start=start, timeout=60)
    guest.expect(b'active=0 popup=1', start=start, timeout=60)
    guest.expect(b'[qpa] interactium-window-destroyed', start=start, timeout=60)
    report['geometry'] = {'initial': editor, 'counter': counter, 'quick_note': quick}
    frame('together', lambda im: title(im, editor) and title(im, counter) and
          im.getpixel((at[0], 525)) != popup.getpixel((at[0], 525)))
    editor_key(guest)
    start = len(guest.output)
    press(guest, 'a')
    guest.expect(b'EDITOR_CHANGE characters=1', start=start, timeout=45)
    # Tab order is the order in which normal windows were created. Keep the
    # independent demo alive and check that the editor regains its own input.
    for _ in range(3):
        start = len(guest.output)
        press(guest, 'tab', 'alt')
        guest.expect(b'active=1 popup=0', start=start, timeout=45)
        pump(guest, .5)
    editor_key(guest)
    start = len(guest.output)
    gesture(guest, dock[DEMO])
    guest.expect(b'MU2_ACTION id=friends.qt_demo', start=start, timeout=60)
    frame('raised_counter', lambda im: title(im, counter) and
          im.getpixel((180, 180)) != initial.getpixel((180, 180)))
    start = len(guest.output)
    gesture(guest, dock[NOTES])
    managed(1, start)
    editor_key(guest)
    moved = editor_gesture(editor, 'drag', (-54, 24), 'moved')
    require((moved['x'], moved['y'], moved['w'], moved['h']) ==
            (editor['x'] - 54, editor['y'] + 24, editor['w'], editor['h']), 'bad move')
    resized = editor_gesture(moved, 'resize', (-21, -25), 'resized')
    require((resized['x'], resized['y'], resized['w'], resized['h']) ==
            (moved['x'], moved['y'], moved['w'] - 21, moved['h'] - 25), 'bad resize')
    report['geometry'].update(moved=moved, resized=resized)
    frame('resized', lambda im: title(im, resized) and not title(im, editor) and not title(im, counter))
    at = menu(NOTES, 2)
    start = len(guest.output)
    gesture(guest, at)
    managed(2, start)
    frame('minimized', lambda im: not title(im, resized) and title(im, counter) and title(im, quick))
    start = len(guest.output)
    gesture(guest, dock[NOTES])
    managed(3, start)
    frame('restored', lambda im: title(im, resized) and not title(im, counter))
    editor_key(guest)

    at = menu(NOTES, 4)
    start = len(guest.output)
    gesture(guest, at)
    managed(4, start)
    guest.expect(b'EDITOR_UNSAVED_GUARD', start=start, timeout=45)
    cancel = point(guest, 'EDITOR_POINT cancel=', start)
    frame('unsaved', lambda im: title(im, resized) and im.getpixel((cancel[0], cancel[1] - 15))[0] > 40)
    gesture(guest, cancel)
    geometry(guest, NOTES, 'editor', 'close_cancelled', start)
    press(guest, 'b')
    guest.expect(b'EDITOR_CHANGE characters=2', start=start, timeout=45)
    require(b'MU1_APP_ENDED' not in guest.output[begin:], 'cancel closed an application')
    start = len(guest.output)
    editor_gesture(resized, 'close', None, 'close_requested')
    discard = point(guest, 'EDITOR_POINT discard=', start)
    gesture(guest, discard)
    guest.expect(b'MU2_EXIT id=xos.notes outcome=1', start=start, timeout=60)
    frame('survivor', lambda im: title(im, counter) and title(im, quick) and not title(im, resized))
    start = len(guest.output)
    gesture(guest, (counter['close_x'], counter['close_y']))
    geometry(guest, DEMO, 'counter', 'closed', start)
    frame('sibling', lambda im: not title(im, counter) and title(im, quick))
    require(guest.output[begin:].count(b'MU1_APP_ENDED') == 1, 'unexpected process exit')
    report['launches'] = launched_apps(guest.output[begin:])
    require([r['id'] for r in report['launches']] == [DEMO, NOTES] and
            len({r['pid'] for r in report['launches']}) == 2, 'wrong application set')
    require(guest.output[begin:].count(b'MU1_SESSION_STARTED') == 1 and
            guest.output[begin:].count(b'[mobius] ready') == 1, 'desktop restarted')
    require(b'XOS QPA: Interactium' not in guest.output[begin:], 'QPA transport failure')
    start = len(guest.output)
    gesture(guest, (36, 534))
    pump(guest, .7)
    logout(guest, start, 1)
    report['after_logout'] = resources(guest)
    require(report['after_logout'] == report['with_graphics'], 'session did not reclaim resources')
    counters = command(guest, 'interactium-resources', b'[mobius-resources]')
    for name in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
        require(re.search(rb'\b' + name.encode() + rb'=0/\d+', counters), 'outstanding ' + name)
    stop_graphics(guest, *services)
    report['after_services'] = resources(guest)
    require(report['after_services'] == report['baseline'], 'graphics resources did not recover')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'build', 'profile', 'packages', 'installed-disk', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--load-timeout', type=int, default=600)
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
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix('.receipt.json') for p in elfs.values()), Path(__file__)]
    frozen = {path: sha_file(path) for path in inputs}
    report = {'status': 'failed', 'system_build_id': metadata['build_id'], 'iso_sha256': frozen[image],
              'system_manifest_sha256': frozen[manifest], 'runner_sha256': frozen[Path(__file__)],
              'profile_sha256': frozen[args.profile], 'source_disk_sha256': frozen[args.installed_disk],
              'frames': {}, 'actions': []}
    try:
        with TemporaryDirectory(dir=output) as tmp:
            disk = Path(tmp) / 'work.img'
            shutil.copyfile(args.installed_disk, disk)
            profile = load_json(args.profile)
            report['installed'] = verify_product_disk(disk, profile, packages, elfs)
            guest = Guest(image, 'mu2_qt', work_disk=disk, log_dir=output)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, output, report, args.load_timeout)
            finally:
                guest.close()
                report['serial_sha256'] = sha_file(output / 'mu2_qt_serial.log')
            require(report['installed'] == verify_product_disk(disk, profile, packages, elfs), 'product changed')
        require(all(sha_file(p) == digest for p, digest in frozen.items()), 'qualification input changed')
        report['status'] = 'passed'
        print('PASS resident Dock, three windows, popup focus loss, Alt+Tab, move, resize, cancel, close and logout')
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
