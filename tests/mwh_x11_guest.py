#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Drive an Ubuntu libxcb client through the MWH broker and real Interactium scanout."""
import argparse
from collections import Counter
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from boot_smoke import Guest
from build_mwh import build
from interactium_guest import write_png
from make_work_disk import create_fat32
from prepare_mwh_x11_inputs import bindings, build_probe, require
from process_smoke import command, resources
from process_wait_any_guest import system_identity, verify_system_identity
from shell_launch_support import sha
from task_smoke import pump, send_bytes
from work_disk import transfer


def reclaim(guest, expected):
    for _ in range(30):
        actual = resources(guest)
        if actual == expected:
            return actual
        pump(guest, 0.1)
    raise AssertionError(f'process resources changed: {actual} vs {expected}')


def vacant(guest):
    pools = ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs')
    for _ in range(20):
        text = command(guest, 'interactium-resources', b'[mobius-resources]')
        counts = {}
        for pool in pools:
            match = re.search(rb'\b' + pool.encode() + rb'=(\d+)/(\d+)', text)
            require(match is not None and int(match[2]) > 0, 'missing Interactium count: ' + pool)
            counts[pool] = [int(match[1]), int(match[2])]
        if not any(used for used, _ in counts.values()):
            return counts
        pump(guest, 0.1)
    raise AssertionError('desktop objects still live: ' + str(counts))


initial = (96, 88, 320, 200)
wide = (52, 32, 413, 245)
geometry = dict(red=initial, green=initial, image=initial, moved=(427, 46, 320, 200),
                cleared=wide, wide=wide, compact=(52, 32, 239, 151), closed=initial)


@lru_cache(maxsize=len(geometry))
def expected_frame(state):
    # Construct an independent RGB reference for every pixel in the crop.
    # The initial hardware cursor at (400, 300) is below the window.
    _, _, w, h = geometry[state]
    if state == 'closed':
        return bytes.fromhex('273342') * (w * h)
    data = bytearray(bytes.fromhex('142338') * (w * h))
    if state == 'cleared':
        return bytes(data)

    def fill(x, y, width, height, color):
        row = bytes.fromhex(color) * width
        for line in range(y, y + height):
            offset = (line * w + x) * 3
            data[offset:offset + len(row)] = row

    active = state != 'red'
    card = '20c798' if active else 'f26052'
    fill(16, 16, w - 32, h - 58, card)
    fill(16, h - 26, w - 32 if active else 96, 10, card)
    for row in range(7):
        strokes = {max(0, 2 - abs(3 - row)), 4 - max(0, 2 - abs(3 - row)), 8, 14}
        if row == 1:
            strokes.update((7, 13))
        if row == 6:
            strokes.update((6, 7, 9, 10, 12, 13, 15, 16))
        for col in strokes:
            fill(w // 2 - 102 + 12 * col, h // 2 - 55 + 12 * row, 12, 12, 'f2f6ff')
    if state in ('image', 'moved'):
        # Iterate over destination coordinates to check the source origin,
        # row pitch, overwrite order, opaque conversion and unchanged margins.
        regions = ((21, 27, 65, 61), (64, 58, 41, 35), (302, 186, 37, 28),
                   (-90, 230, 21, 9), (-7, -5, 35, 23))
        for i, (left, top, width, height) in enumerate(regions):
            for y in range(max(0, top), min(h, top + height)):
                for x in range(max(0, left), min(w, left + width)):
                    dx, dy = x - left, y - top
                    at = 3 * (w * y + x)
                    data[at:at + 3] = bytes(((203 + 5 * dx + dy + 23 * i) & 255,
                                             (83 + 2 * dx + 7 * dy + 19 * i) & 255,
                                             (17 + 3 * dx + 5 * dy + 13 * i) & 255))
    return bytes(data)


def expected_scene(state):
    return window_scene(geometry[state], expected_frame(state))


def window_scene(bounds, window):
    # Compare the entire band containing the old and new window rectangles.
    # At each capture the hardware cursor is below row 287.
    scene = bytearray(bytes.fromhex('273342') * (800 * 288))
    x, y, w, h = bounds
    require(0 <= x < x + w <= 800 and 0 <= y < y + h <= 288, 'window outside checked scene')
    require(len(window) == w * h * 3, 'unexpected RGB length')
    for line in range(h):
        offset = ((y + line) * 800 + x) * 3
        scene[offset:offset + w * 3] = window[line * w * 3:(line + 1) * w * 3]
    return bytes(scene)


def snapshot(guest, out, name, state):
    return capture(guest, out, name, geometry[state], expected_scene(state))


def capture(guest, out, name, bounds, reference, *, start=None, timeout=15):
    ppm, png = out / 'scanout.ppm', out / (name + '.png')
    header = b'P6\n800 600\n255\n'
    deadline = time.monotonic() + timeout
    while True:
        guest.qmp('screendump', {'filename': str(ppm)})
        data = ppm.read_bytes()
        ppm.unlink()
        require(data.startswith(header) and len(data) == len(header) + 800 * 600 * 3,
                'unexpected QEMU scanout format')
        rgb = data[len(header):]
        if rgb[:len(reference)] == reference:
            break
        if start is not None and b'xsh> ' in guest.output[start:]:
            write_png(png, rgb, 800, 600)
            raise AssertionError(f'early client exit before {name}: {guest.output[start:][-1500:]!r}')
        if time.monotonic() >= deadline:
            write_png(png, rgb, 800, 600)
            raise AssertionError('missing frame: ' + name)
        pump(guest, 0.1 if start is None else 0.5)
    write_png(png, rgb, 800, 600)
    left, top, w, h = bounds
    window = b''.join(rgb[(y * 800 + left) * 3:(y * 800 + left + w) * 3] for y in range(top, top + h))
    return {'frame': name, 'file': png.name, 'sha256': sha(png), 'geometry': bounds,
            'window_rgb_sha256': hashlib.sha256(window).hexdigest()}


def wait_for(guest, start, marker, timeout=45):
    found = guest.expect_any((marker, b'xsh> '), start=start, timeout=timeout)
    if found != marker:
        raise AssertionError(f'early client exit before {marker!r}: {guest.output[start:][-1500:]!r}')
    return guest.output.index(marker, start) + len(marker)


def key(guest, *codes):
    for down, order in ((True, codes), (False, reversed(codes))):
        for code in order:
            data = {'down': down, 'key': {'type': 'qcode', 'data': code}}
            guest.qmp('input-send-event', {'events': [{'type': 'key', 'data': data}]})
            pump(guest, 0.05)


def drag_outside(guest, start):
    def event(kind, **data):
        guest.qmp('input-send-event', {'events': [{'type': kind, 'data': data}]})
        pump(guest, 0.06)

    def move(axis, distance):
        while distance:
            delta = min(80, max(-80, distance))
            event('rel', axis=axis, value=delta)
            distance -= delta

    # Normalize from either starting position using the screen edges.
    move('x', -800)
    move('y', -600)
    move('x', 558)
    move('y', 134)
    event('btn', button='left', down=True)
    pressed = wait_for(guest, start, b'MWH_X11_BUTTON_PRESS')
    move('x', 411 - 558)
    move('y', 350 - 134)
    event('btn', button='left', down=False)
    return wait_for(guest, pressed, b'MWH_X11_DRAG_RELEASE')


def run_window(guest, out, mode, baseline, counters, record):
    line = 'interactium-session /bin/mwh --x11 /bin/x11_probe' + (' --path' if mode == 'path' else '')
    record.update(entry=line, status='failed', frames=[])
    start = len(guest.output)
    send_bytes(guest, line.encode() + b'\r')
    connected = wait_for(guest, start, b'MWH_X11_XCB_CONNECTED', timeout=90)
    first = wait_for(guest, connected, b'MWH_X11_EXPOSE_RED')
    parked = wait_for(guest, first, b'MWH_POLL_PARKED ')
    record['frames'].append(snapshot(guest, out, mode + '_red', 'red'))
    for code, marker, state in [('a', b'MWH_X11_KEY_A_GREEN', 'green'),
                                ('p', b'MWH_X11_PUT_IMAGE', 'image'),
                                ('m', b'MWH_X11_MOVE_PRESERVED', 'moved'),
                                (None, b'MWH_X11_RESIZE_CLEAR', 'cleared'),
                                ('d', b'MWH_X11_REDRAW_WIDE', 'wide'),
                                ('s', b'MWH_X11_REDRAW_COMPACT', 'compact')]:
        if code:
            key(guest, code)
            resumed = wait_for(guest, parked, b'MWH_POLL_WAKE ')
        else:
            resumed = drag_outside(guest, parked)
        changed = wait_for(guest, resumed, marker)
        parked = wait_for(guest, changed, b'MWH_POLL_PARKED ')
        record['frames'].append(snapshot(guest, out, mode + '_' + state, state))
    key(guest, 'ctrl', 'shift', 'left')
    resumed = wait_for(guest, parked, b'MWH_POLL_WAKE ')
    released = wait_for(guest, resumed, b'MWH_X11_CHORD_RELEASED')
    parked = wait_for(guest, released, b'MWH_POLL_PARKED ')
    key(guest, 'q')
    resumed = wait_for(guest, parked, b'MWH_POLL_WAKE ')
    destroyed = wait_for(guest, resumed, b'MWH_X11_DESTROYED')
    done = wait_for(guest, destroyed, b'MWH_X11_PROBE_PASS')
    guest.expect(b'xsh> ', start=done, timeout=45)
    reply = bytes(guest.output[start:])
    for marker in (b'MWH_TARGET_CODE 0', b'MWH_TARGET_OUTCOME 1', b'kind=exited code=0'):
        require(marker in reply, 'target, broker or launcher failed: ' + repr(reply[-1000:]))
    calls = Counter(int(number) for number in re.findall(rb'MWH_SYSCALL (\d+)\r?\n', reply))
    peer = b'MWH_X11_PEER_PATH' if mode == 'path' else b'MWH_X11_PEER_ABSTRACT'
    require(peer in reply and calls[51] and calls[52] >= 2, 'missing or incorrect X11 socket names')
    require(all(calls[number] for number in (41, 42, 20, 47, 7)), 'missing XCB transport calls')
    record['transport_syscalls'] = {name: calls[number] for name, number in
                                    [('socket', 41), ('connect', 42), ('writev', 20), ('recvmsg', 47), ('poll', 7),
                                     ('getsockname', 51), ('getpeername', 52)]}
    record['unsupported_syscalls'] = sorted(set(map(int, re.findall(rb'MWH_UNSUPPORTED syscall=(\d+)', reply))))
    require(not {51, 52}.intersection(record['unsupported_syscalls']), 'socket name fallback')
    record['after'] = reclaim(guest, baseline)
    record['desktop_after'] = vacant(guest)
    require(record['desktop_after'] == counters, 'desktop resource capacity changed')
    record['frames'].append(snapshot(guest, out, mode + '_closed', 'closed'))
    record['status'] = 'passed'
    print('PASS', line, flush=True)


def desktop_pids(started):
    # A scheduler migration can split a supervisor line at any byte on SMP.
    # Strip only complete migration records from the parsing copy.
    reply = re.sub(rb'\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n', b'', started)
    displays = re.findall(rb'\[display-start\] pid=(\d+) result=0\r?\n', reply)
    services = re.findall(rb'\[interactium-start\] pid=(\d+) display=(\d+)\r?\n', reply)
    require(len(displays) == len(services) == 1 and displays[0] == services[0][1],
            'missing or inconsistent desktop startup records: ' + repr(started[-1200:]))
    service, display = map(int, services[0])
    require(service > 0 and display > 0 and service != display, 'invalid desktop PIDs')
    return service, display


def start_desktop(guest, report):
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    require(f'[smp] event=runtime online={report["cpus"]}'.encode() in guest.output, 'wrong CPU count')
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'xsh> ')
    # On SMP a demo killed before 'audio stop' may still be reclaiming.
    for _ in range(30):
        initial = resources(guest)
        if initial[1:] == (2, 0):
            break
        pump(guest, 0.1)
    require(initial[1:] == (2, 0), 'startup tasks did not settle')
    report['initial'] = initial
    started = command(guest, 'interactium-start', b'[interactium-service] ready', timeout=60)
    processes = desktop_pids(started)
    report['baseline'] = resources(guest)
    report['desktop_baseline'] = vacant(guest)
    return processes


def stop_desktop(guest, report, processes):
    for pid in processes:
        command(guest, f'kill {pid}', b'kill: accepted')
        command(guest, f'wait {pid}', b'kind=killed')
    report['final'] = reclaim(guest, report['initial'])


def run(guest, out, report):
    processes = start_desktop(guest, report)
    baseline, counters = report['baseline'], report['desktop_baseline']
    cases = [('exec-driver /bin/mwh --x11 /bin/x11_probe', b'MWH_X11_LAUNCHER_DENIED ', 125),
             ('exec-driver /bin/mwh /bin/x11_probe --disabled', b'MWH_X11_DISABLED', 0)]
    for line, marker, code in cases:
        reply = command(guest, line, b'kind=', timeout=90)
        require(marker in reply and f'kind=exited code={code}'.encode() in reply and
                b'MWH_X11_XCB_CONNECTED' not in reply, 'bad disabled-display result: ' + repr(reply[-1200:]))
        require(vacant(guest) == counters, 'disabled display retained desktop resources')
        report['checks'].append({'entry': line, 'exit': code, 'after': reclaim(guest, baseline), 'status': 'passed'})
        print('PASS', line, flush=True)
    for mode in ('path', 'display'):
        record = {}
        report['checks'].append(record)
        run_window(guest, out, mode, baseline, counters, record)
    stop_desktop(guest, report, processes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'inputs', 'thread-inputs', 'x11-inputs', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    system, runtime, headers, x11 = (p.resolve(strict=True) for p in
                                     (args.system, args.inputs, args.thread_inputs, args.x11_inputs))
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    report = {'status': 'failed', 'cpus': args.cpus, 'checks': [], 'runner_sha256': sha(Path(__file__)),
              'scope': 'Linux libxcb rectangles, ZPixmap, window configuration and captured pointer via MWH',
              'not_run': ['full X11 protocol', 'Linux desktop application suite', 'long-duration stress']}
    try:
        identity = report['system'] = system_identity(system)
        native = build(system, out / 'native')
        native_receipt = json.loads((out / 'native/build_receipt.json').read_bytes())
        probe = build_probe(x11, headers, runtime, out / 'linux')
        report['native_sha256'] = native_receipt['elf_sha256']
        report['probe_sha256'] = probe['elf_sha256']
        report['build_receipts'] = {name: sha(out / name / 'build_receipt.json') for name in ('native', 'linux')}
        report['qemu'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        files = {'/bin/mwh': native, '/mwh/rootfs/bin/x11_probe': out / 'linux/x11_probe.elf'}
        for base, key in ((runtime, 'runtime_files'), (x11, 'x11_files')):
            files.update({'/mwh/' + name: base / name for name in probe[key] if name.startswith('rootfs/')})
        with TemporaryDirectory(prefix='mwh_x11_disk_') as temp:
            disk = Path(temp) / 'work.img'
            create_fat32(disk, 512)
            for folder in ('/bin', '/mwh', '/mwh/rootfs', '/mwh/rootfs/bin', '/mwh/rootfs/lib',
                           '/mwh/rootfs/lib/x86_64-linux-gnu', '/mwh/rootfs/lib64'):
                transfer(disk, 'mkdir', folder)
            for destination, path in files.items():
                transfer(disk, 'import', destination, path)
            report['disk_sha256'] = sha(disk)
            guest = Guest(system / 'xos-install.iso', 'x11', work_disk=disk, log_dir=out, cpus=args.cpus)
            try:
                run(guest, out, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha(out / 'x11_serial.log')
        verify_system_identity(system, identity)
        require(all(probe[k] == v for k, v in bindings(x11, headers, runtime).items()), 'Linux inputs changed')
        require(all(sha(root / name) == value for name, value in native_receipt['sources'].items()),
                'MWH sources changed')
        require(all(sha(out / name / 'build_receipt.json') == value for name, value in report['build_receipts'].items())
                and sha(files['/mwh/rootfs/bin/x11_probe']) == probe['elf_sha256']
                and sha(native) == native_receipt['elf_sha256'] and sha(Path(__file__)) == report['runner_sha256'],
                'X11 acceptance inputs changed')
        report['status'] = 'passed_subset'
    except BaseException as error:
        report['failure'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS MWH Linux XCB guest', args.cpus, 'vCPU')


if __name__ == '__main__':
    main()
