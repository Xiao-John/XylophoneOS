#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Boot the shipped ISO on a fresh disk. Remove the CD for an independent cold boot."""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from mobius_mu7_startup_guest import capture, desktop_visible
from run_qemu import MACHINE, QmpPipe, pipe_qmp_command
from xypm_format import require, sha_file


def open_app(qmp, serial, app):
    marker = rb'MU2_DOCK id=' + re.escape(app.encode()) + rb' xy=(\d+),(\d+)'
    point = re.search(marker, serial.read_bytes())
    require(point is not None, 'missing Dock entry for ' + app)
    x, y = map(int, point.groups())
    require(x < 800 and y < 600, 'Dock point outside screen')

    def move(dx, dy):
        qmp('input-send-event', {'events': [
            {'type': 'rel', 'data': {'axis': axis, 'value': delta}}
            for axis, delta in (('x', dx), ('y', dy))]})
        time.sleep(.06)

    for _ in range(9):
        move(-100, -100)
    for offset in range(0, max(x, y), 80):
        move(min(80, max(0, x - offset)), min(80, max(0, y - offset)))
    for down in (True, False):
        qmp('input-send-event', {'events': [{'type': 'btn', 'data': {'button': 'left', 'down': down}}]})
        time.sleep(.2)


@contextmanager
def machine(folder, backend, disk, iso):
    folder.mkdir()
    monitor = folder / 'qmp'
    link = QmpPipe(monitor)
    serial = folder / 'serial.log'
    debug = folder / 'setup.log'
    cmd = [os.environ.get('QEMU', 'qemu-system-x86_64'), '-machine', MACHINE, '-accel', 'tcg',
           '-smp', '1', '-m', '1024', '-cpu', 'qemu64,+rdrand', '-vga', 'std', '-display', 'none',
           '-nic', 'none', '-no-reboot', '-serial', f'file:{serial}', '-debugcon', f'file:{debug}',
           '-qmp', f'pipe:{monitor}', '-drive', f'file={disk},format=raw,if=none,id=target',
           '-device', ('virtio-blk-pci,drive=target,disable-legacy=on,addr=06.0' if backend == 'virtio'
                       else 'ide-hd,drive=target,bus=ide.0,unit=0')]
    if iso:
        cmd += ['-cdrom', iso, '-boot', 'order=d,strict=on']
    else:
        cmd += ['-boot', 'order=c,strict=on']
    process = subprocess.Popen(cmd)
    try:
        def qmp(name, arguments=None):
            return pipe_qmp_command(monitor, name, arguments)

        def wait(token, log=debug, timeout=240):
            deadline = time.monotonic() + timeout
            while not log.exists() or token.encode() not in log.read_bytes():
                require(process.poll() is None, 'QEMU exited')
                if time.monotonic() > deadline:
                    capture(qmp, folder, 'failure')
                    raise TimeoutError(token)
                time.sleep(.1)
            print(folder.name, token, flush=True)

        def key(code):
            qmp('send-key', {'keys': [{'type': 'qcode', 'data': code}], 'hold-time': 65})
            time.sleep(.2)

        qmp('query-status')
        yield qmp, wait, key, serial
    finally:
        try:
            if process.poll() is None:
                pipe_qmp_command(monitor, 'quit')
                process.wait(timeout=10)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            link.close()
            for suffix in ('.in', '.out', '.lock', '.negotiated'):
                monitor.with_suffix(suffix).unlink(missing_ok=True)


def exercise(args):
    iso = args.iso.resolve(strict=True)
    receipt = json.loads(iso.with_suffix('.json').read_text())
    require(sha_file(iso) == receipt['iso_sha256'], 'ISO digest differs')
    out = args.output.absolute()
    out.mkdir(parents=True)
    expected = receipt['builds'][args.backend]
    frames = {}
    with TemporaryDirectory(dir=out) as temp:
        disk = Path(temp) / 'target.img'
        with disk.open('xb') as target:
            target.truncate(1 << 30)
        if args.reject:
            if args.reject == 'damaged':
                modified = Path(temp) / 'broken.iso'
                shutil.copyfile(iso, modified)
                with modified.open('r+b') as stream:
                    stream.seek(-32768, os.SEEK_END)
                    value = stream.read(1)[0]
                    stream.seek(-1, os.SEEK_CUR)
                    stream.write(bytes([value ^ 1]))
                iso = modified
            if args.reject == 'small':
                with disk.open('r+b') as target:
                    target.truncate(64 << 20)
            if args.reject == 'occupied':
                with disk.open('r+b') as target:
                    target.seek(receipt['installed_bytes'] - 1)
                    target.write(b'!')
            before = sha_file(disk)
            with machine(out / args.reject, args.backend, disk, iso) as (qmp, wait, key, _):
                if args.reject == 'small':
                    wait('Disk too small')
                else:
                    wait('Check blank disk')
                    key('ret')
                    if args.reject == 'damaged':
                        wait('Install XOS on Disk 0')
                        key('ret')
                        wait('checksum failed')
                    elif args.reject == 'cancel':
                        wait('Install XOS on Disk 0')
                        key('esc')
                        wait('Cancelled')
                    else:
                        wait('Disk contains data')
            require(sha_file(disk) == before, 'disk changed on rejected setup')
            return
        folder = out / 'installer'
        with machine(folder, args.backend, disk, iso) as (qmp, wait, key, serial):
            wait('Check blank disk')
            wait('Virtio block' if args.backend == 'virtio' else 'IDE primary')
            capture(qmp, folder, 'welcome')
            key('ret')
            wait('Install XOS on Disk 0')
            key('ret')
            wait('Installation complete', timeout=180)
            capture(qmp, folder, 'complete')
            if args.chain:
                key('ret')
                wait('build=' + expected, serial)
                wait('[mobius] ready', serial)
                capture(qmp, folder, 'first', desktop_visible)
        if not args.chain:
            with disk.open('rb') as installed, iso.open('rb') as medium:
                pos = receipt['partition_offset']
                size = receipt['volume_bytes']
                from make_iso import BOOT_RBA, SECTOR
                base = (BOOT_RBA + 7) * SECTOR
                medium.seek(base + (pos if args.backend == 'ata' else 0))
                require(installed.read(pos) == medium.read(pos), 'wrong boot image')
                medium.seek(base + pos * 2)
                require(installed.read(size) == medium.read(size), 'wrong desktop volume')
                while data := installed.read(1 << 20):
                    require(data == bytes(len(data)), 'unexpected writes outside image')
        folder = out / 'cold'
        with machine(folder, args.backend, disk, None) as (qmp, wait, key, serial):
            wait('build=' + expected, serial)
            wait('XylophoneOS ' + receipt['version'], serial)
            wait('MU1_SESSION_STARTED', serial)
            wait('[mobius] ready', serial)
            capture(qmp, folder, 'desktop', desktop_visible)
            if args.apps:
                wait('MU2_DOCK id=friends.qt_demo xy=', serial)
                open_app(qmp, serial, 'friends.qt_demo')
                wait('MU2_WINDOW app=friends.qt_demo window=quick_note event=ready', serial)
                time.sleep(.6)
                open_app(qmp, serial, 'xos.notes')
                wait('QT_EDITOR_READY', serial)
                key('right')
                wait('EDITOR_KEY key=16777236 ', serial)
                capture(qmp, folder, 'applications')
            require(b'[panic]' not in serial.read_bytes(), 'cold boot panic')
        for frame in out.glob('*/*.png'):
            frames[frame.relative_to(out).as_posix()] = sha_file(frame)
    require(sha_file(iso) == receipt['iso_sha256'], 'ISO changed')
    result = dict(build=expected, version=receipt['version'], backend=args.backend, frames=frames,
                  iso_sha256=receipt['iso_sha256'], chain=args.chain, cold_desktop=True)
    (out / 'result.json').write_text(json.dumps(result, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--backend', choices=['virtio', 'ata'], default='virtio')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--chain', action='store_true')
    parser.add_argument('--apps', action='store_true')
    mode.add_argument('--reject', choices=['cancel', 'small', 'occupied', 'damaged'])
    exercise(parser.parse_args())
