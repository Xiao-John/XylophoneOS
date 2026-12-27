# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure visible pointer response and menu animation in QEMU (host wall time).

Uses an ephemeral QEMU snapshot; never changes the supplied work disk. Screenshot
polling includes QEMU scanout and host overhead, so results are end-to-end bounds,
not guest CPU timings. Compare runs on the same machine with the same arguments.
"""
import argparse
import json
from pathlib import Path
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path, required=True)
    parser.add_argument('--disk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--program', default='/MOBIUS_DESKTOP.ELF',
                        help='guest path of the desktop executable')
    args = parser.parse_args()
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
        serial('interactium-run --background ' + args.program)
        expect('[mobius] ready')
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

        def cursor_at(im, x, y):
            return (im.getpixel((x, y)) == (16, 24, 32)
                    and im.getpixel((x + 1, y + 6)) == (245, 247, 250)
                    and im.getpixel((x, y + 17)) == (16, 24, 32))

        def wait_cursor(x, y, start):
            while time.monotonic() - start < 20:
                if cursor_at(screenshot(), x, y):
                    return round((time.monotonic() - start) * 1000, 2)
                time.sleep(.01)
            raise AssertionError(f'Pointer did not reach {x},{y}')

        time.sleep(3)
        screenshot().save(out / 'desktop.png')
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
        start = time.monotonic()
        button(False)
        samples = []
        busy = []
        previous = None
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
            if pixels != previous:
                samples.append(elapsed)
                previous = pixels
                im.save(out / f'menu-{len(samples):02}.png')
            time.sleep(.03)
        result = {'idle_pointer_ms': idle, 'menu_pointer_ms': busy,
                  'idle_pointer_median_ms': statistics.median(idle),
                  'menu_pointer_median_ms': statistics.median(busy),
                  'menu_pointer_max_ms': max(busy), 'menu_scanout_change_ms': samples,
                  'measurement': 'host wall time including QMP and screenshot polling; no FPS claim'}
        (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
        print(json.dumps(result, indent=2), flush=True)
    finally:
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
