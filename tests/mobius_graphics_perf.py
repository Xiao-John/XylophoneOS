# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure visible pointer response and menu animation in QEMU (host wall time).

Uses an ephemeral QEMU snapshot; never changes the supplied work disk. Screenshot
polling includes QEMU scanout and host overhead, so results are end-to-end bounds,
not guest CPU timings. Compare runs on the same machine with the same arguments.
"""
import argparse
from functools import lru_cache
import hashlib
import json
from pathlib import Path
import re
import socket
import statistics
import subprocess
import sys
import threading
import time
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from run_qemu import qemu_command
from mobius_guest_frames import add_load_timeout, application_grid_ready, capture, desktop_ready


@lru_cache(maxsize=1)
def pointer_templates():
    """Find the opaque core and outline of the desktop's arrow and hand."""
    asset = ROOT / 'src/user/programs/cursor_assets.hpp'
    body = asset.read_text().split('cursor_masks', 1)[1].split('=', 1)[1]
    values = list(map(int, re.findall(r'\d+', body)))
    if len(values) != 13 * 32 * 32:
        raise ValueError('unexpected Interactium cursor masks')
    templates = []
    for index, hot_x, hot_y in ((0, 5, 4), (2, 16, 16)):
        mask = values[index * 1024:(index + 1) * 1024]
        core, edges = [], []
        for position, alpha in enumerate(mask):
            if alpha != 255:
                continue
            row, col = divmod(position, 32)
            core.append((col - hot_x, row - hot_y))
            for dx, dy in ((-2, 0), (2, 0), (0, -2), (0, 2)):
                if (0 <= col + dx < 32 and 0 <= row + dy < 32
                        and mask[position + dy * 32 + dx] == 0):
                    edges.append((len(core) - 1, col + dx - hot_x, row + dy - hot_y))
        templates.append((core, edges))
    return templates


def cursor_at(im, x, y):
    # Interactium tints each frame according to the wallpaper. A scene
    # contributes at most 25/255 per channel inside a fully opaque mask.
    # A flat patch of wallpaper has no matching outline.
    pixels = im.load()
    if (pixels[x, y] == (16, 24, 32) and pixels[x + 1, y + 6] == (245, 247, 250)
            and pixels[x, y + 17] == (16, 24, 32)):
        return True
    for core, edges in pointer_templates():
        inside = [pixels[x + dx, y + dy] for dx, dy in core]
        if any(max(ch) - min(ch) > 25 for ch in zip(*inside)):
            continue
        differences = [abs(sum(inside[i]) - sum(pixels[x + dx, y + dy]))
                       for i, dx, dy in edges]
        if statistics.median(differences) >= 24:
            return True
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path, required=True)
    parser.add_argument('--disk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--program', default='/MOBIUS_DESKTOP.ELF',
                        help='guest path of the desktop executable')
    parser.add_argument('--upload', choices=('shared', 'copied'), help='require this negotiated QPA transport')
    add_load_timeout(parser)
    args = parser.parse_args()
    if args.load_timeout <= 0:
        parser.error('--load-timeout must be positive')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1', 0))
        port = reservation.getsockname()[1]
    command = qemu_command(args.iso.resolve(), iso=True, display='none', work_disk=args.disk.resolve())
    command += ['-snapshot', '-qmp', f'tcp:127.0.0.1:{port},server=on,wait=off']
    process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, bufsize=0)
    output = bytearray()

    def read():
        with (out / 'serial.log').open('wb') as log:
            while data := process.stdout.read(4096):
                output.extend(data)
                log.write(data)
                log.flush()
    reader = threading.Thread(target=read, daemon=True)
    reader.start()

    def expect(marker, timeout=120):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if marker.encode() in output:
                return
            if process.poll() is not None:
                break
            time.sleep(.02)
        raise AssertionError(f'Missing {marker}: {output[-2000:]!r}')

    def serial(command):
        for byte in (command + '\r\n').encode():
            process.stdin.write(bytes([byte]))
            time.sleep(.003)

    sock = None
    try:
        expect('xos64> ')
        serial('run')
        expect('xsh> ')
        serial('demo quiet')
        expect('[sup] demo tasks stopped')
        serial('interactium-start')
        expect('[interactium-service] ready')
        launch = time.monotonic()
        serial('interactium-run --background ' + args.program)
        expect('[mobius] ready', args.load_timeout)
        uploads = re.findall(rb'\[qpa\] upload=(shared|copied) capacity=(\d+)', output)
        if uploads not in ([(b'shared', b'65536')], [(b'copied', b'4000')]) and args.upload:
            raise AssertionError(f'Unexpected upload negotiation: {uploads}')
        upload = uploads[0][0].decode() if uploads else 'unreported'
        if args.upload and upload != args.upload:
            raise AssertionError(f'Expected {args.upload}, received {upload}')
        sock = socket.create_connection(('127.0.0.1', port), timeout=20)
        stream = sock.makefile('rwb', buffering=0)
        stream.readline()

        def qmp(execute, arguments=None):
            stream.write(json.dumps({'execute': execute, 'arguments': arguments or {}}).encode() + b'\n')
            while True:
                response = json.loads(stream.readline())
                if 'error' in response:
                    raise AssertionError(response)
                if 'return' in response:
                    return response['return']
        qmp('qmp_capabilities')

        def screenshot():
            path = out / 'sample.ppm'
            qmp('screendump', {'filename': str(path)})
            with Image.open(path) as im:
                return im.convert('RGB')

        def motion(dx, dy):
            qmp('input-send-event', {'events': [
                {'type': 'rel', 'data': {'axis': 'x', 'value': dx}},
                {'type': 'rel', 'data': {'axis': 'y', 'value': dy}}]})

        def wait_cursor(x, y, start):
            while time.monotonic() - start < 20:
                if cursor_at(screenshot(), x, y):
                    return round((time.monotonic() - start) * 1000, 2)
                time.sleep(.01)
            raise AssertionError(f'Pointer did not reach {x},{y}')

        capture(qmp, out, 'desktop', desktop_ready)
        desktop_seconds = round(time.monotonic() - launch, 3)
        # Start at the known display focus-reset position (400,300).
        x, y = 400, 300
        idle = []
        for dx, dy in [(20, 10), (-30, 15), (40, -20), (-20, 10), (10, -5)]:
            start = time.monotonic()
            motion(dx, dy)
            x += dx
            y += dy
            idle.append(wait_cursor(x, y, start))
            time.sleep(.1)
        # Move onto the Dock expansion tile in <=100 pixel packets.
        while (x, y) != (270, 570):
            dx, dy = max(-100, min(100, 270-x)), max(-100, min(100, 570-y))
            motion(dx, dy)
            x += dx
            y += dy
            time.sleep(.12)
        wait_cursor(x, y, time.monotonic())
        time.sleep(.5)
        def button(down):
            qmp('input-send-event', {'events': [{'type': 'btn', 'data': {'button': 'left', 'down': down}}]})
        button(True)
        time.sleep(.1)
        previous = screenshot().crop((0, 40, 800, 500)).tobytes()
        start = time.monotonic()
        button(False)
        samples = []
        busy = []
        grid_ms = None
        # Track changes away from cursor/Dock/clock. Count scanout changes,
        # not full frames: the old tiled transport can expose partial frames.
        for index in range(45):
            dx = 8 if index % 2 == 0 else -8
            sent = time.monotonic()
            motion(dx, 0)
            x += dx
            busy.append(wait_cursor(x, y, sent))
            im = screenshot()
            pixels = im.crop((0, 40, 800, 500)).tobytes()
            elapsed = round((time.monotonic() - start) * 1000, 2)
            if grid_ms is None and application_grid_ready(im):
                grid_ms = elapsed
            if pixels != previous:
                samples.append(elapsed)
                previous = pixels
                im.save(out / f'menu-{len(samples):02}.png')
            time.sleep(.03)
        if grid_ms is None:
            capture(qmp, out, 'grid', application_grid_ready)
            grid_ms = round((time.monotonic() - start) * 1000, 2)
        result = {'upload': upload, 'desktop_ready_s': desktop_seconds, 'grid_ready_ms': grid_ms,
                  'iso_sha256': hashlib.sha256(args.iso.read_bytes()).hexdigest(),
                  'idle_pointer_ms': idle, 'menu_pointer_ms': busy,
                  'idle_pointer_median_ms': statistics.median(idle),
                  'menu_pointer_median_ms': statistics.median(busy),
                  'menu_pointer_max_ms': max(busy), 'menu_scanout_change_ms': samples,
                  'menu_sampling_end_ms': elapsed,
                  'grid_in_sampling_window': grid_ms <= elapsed,
                  'measurement': 'host wall time including QMP and screenshot polling; no FPS claim'}
        (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
        print(json.dumps(result, indent=2), flush=True)
    finally:
        (out / 'sample.ppm').unlink(missing_ok=True)
        if sock:
            sock.close()
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        reader.join(timeout=5)


if __name__ == '__main__':
    main()
