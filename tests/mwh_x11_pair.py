#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check two overlapping XCB windows on one connection in XOS and Ubuntu/Xvfb."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import subprocess

from PIL import Image, ImageDraw
import mwh_x11_guest as xos
import mwh_x11_linux_control as linux
import mwh_x11_xwud as guests
from mwh_linux_control_inputs import digest, lock_path, tools
from mwh_process_linux_control import kernel_sha, busybox_sha
from prepare_mwh_x11_inputs import bindings, build_probe, require, sha

root = Path(__file__).resolve().parents[1]
fixtures = root / 'tests/fixtures/mwh'
client, controller = fixtures / 'x11_pair.c', fixtures / 'x11_pair_control.c'
entry = 'interactium-session /bin/mwh --x11 /bin/x11_pair'
bounds = (0, 0, 800, 288)
# Action producing the stage and expected private stacking order, bottom to top.
stages = {'both': (None, 'AB'), 'b_moved': ('m', 'AB'), 'a_raised': ((96, 112), 'BA'),
          'a_moved': ('a', 'BA'), 'b_raised': ((190, 82), 'AB'), 'a_alone': ('x', 'A'),
          'a_final': ('d', 'A'), 'closed': ('q', '')}
markers = ['MWH_PAIR_' + name.upper() for name in stages]


def scenes():
    """Render the visible bands independently of both the client and compositor."""
    glyphs = {'A': ('.###.', '#...#', '#...#', '#####', '#...#', '#...#', '#...#'),
              'B': ('####.', '#...#', '#...#', '####.', '#...#', '#...#', '####.')}
    sizes = {'A': (272, 186), 'B': (250, 170)}
    panes = {'A': (56, 36, '#236bbb'), 'B': (218, 82, '#e17e31')}
    updates = {'b_moved': ('B', (166, 54, '#8652bd')), 'a_moved': ('A', (280, 96, '#179683')),
               'a_final': ('A', (440, 44, '#2767c9'))}
    frames = {}
    for name, (_, order) in stages.items():
        if name in updates:
            index, value = updates[name]
            panes[index] = value
        image = Image.new('RGB', (800, 288), '#273342')
        for index in order:
            x, y, color = panes[index]
            w, h = sizes[index]
            pane = Image.new('RGB', (w, h), '#142338')
            painter = ImageDraw.Draw(pane)
            painter.rectangle((12, 12, w - 13, h - 35), fill=color)
            painter.rectangle((12, h - 22, w - 13, h - 13), fill=color)
            for row, bits in enumerate(glyphs[index]):
                for column, bit in enumerate(bits):
                    if bit == '#':
                        left = (w - 70) // 2 + 14 * column
                        top = (h - 120) // 2 + 14 * row
                        painter.rectangle((left, top, left + 13, top + 13), fill='#f2f6ff')
            image.paste(pane, (x, y))
        frames[name] = image.tobytes()
    return frames


def clients(args, out, inputs, expected):
    files = {'bin/x11_pair': (out / 'client/x11_pair.elf').read_bytes()}
    require(digest(files['bin/x11_pair']) == expected, 'client executable changed')
    for base, key in ((args.x11_inputs, 'x11_files'), (args.inputs, 'runtime_files')):
        for name, checksum in inputs[key].items():
            if name.startswith('rootfs/'):
                data = (base / name).read_bytes()
                require(digest(data) == checksum, 'client library changed: ' + name)
                files[name.removeprefix('rootfs/')] = data
    return files


def run_xos(guest, out, report, pixels):
    processes = xos.start_desktop(guest, report)
    record = report['case'] = {'entry': entry, 'frames': [], 'status': 'failed'}
    start = position = len(guest.output)
    xos.send_bytes(guest, entry.encode() + b'\r')
    for name, (action, order) in stages.items():
        if action:
            if isinstance(action, tuple):
                guests.click(guest, *action)
            else:
                xos.key(guest, action)
            position = xos.wait_for(guest, position, b'MWH_POLL_WAKE ')
        position = xos.wait_for(guest, position, ('MWH_PAIR_' + name.upper()).encode(), timeout=120)
        if order:
            position = xos.wait_for(guest, position, b'MWH_POLL_PARKED ')
        else:
            guest.expect(b'xsh> ', start=position, timeout=60)
        frame = xos.capture(guest, out, name, bounds, pixels[name], start=start if order else None, timeout=25)
        record['frames'].append(frame)
        print('PASS XOS', name, frame['window_rgb_sha256'], flush=True)
    reply = bytes(guest.output[start:])
    require(re.findall(r'^MWH_PAIR_\w+', reply.decode(errors='replace'), re.M) == markers, 'wrong client sequence')
    for marker in (b'MWH_TARGET_CODE 0', b'MWH_TARGET_OUTCOME 1', b'kind=exited code=0'):
        require(marker in reply, 'target, broker or launcher failed: ' + repr(reply[-1200:]))
    calls = Counter(map(int, re.findall(rb'MWH_SYSCALL (\d+)\r?\n', reply)))
    record['transport_syscalls'] = {op: calls[n] for op, n in
                                    [('socket', 41), ('connect', 42), ('writev', 20), ('recvmsg', 47), ('poll', 7)]}
    require(all(record['transport_syscalls'].values()), 'missing XCB transport calls')
    record['unsupported_syscalls'] = sorted(set(map(int, re.findall(rb'MWH_UNSUPPORTED syscall=(\d+)', reply))))
    guests.check_idle(guest, record, report)
    xos.stop_desktop(guest, report, processes)


def check_xos(out, report, pixels):
    item = report['case']
    require(report['initial'] == report['final'] and item['status'] == 'passed' and
            item['after'] == report['baseline'] and item['desktop_after'] == report['desktop_baseline'] and
            all(value[0] == 0 for value in item['desktop_after'].values()) and
            sha(out / 'pair_serial.log') == report['serial_sha256'], 'incomplete XOS run')
    frames = {}
    for name, record in zip(stages, item['frames'], strict=True):
        png = out / (name + '.png')
        require(record['frame'] == name and record['file'] == png.name and sha(png) == record['sha256'] and
                tuple(record['geometry']) == bounds, 'changed XOS capture: ' + name)
        with Image.open(png) as image:
            require(image.mode == 'RGB' and image.size == (800, 600), 'unexpected screen: ' + name)
            raw = image.crop(bounds).tobytes()
        frames[name] = digest(raw)
        require(raw == pixels[name] and frames[name] == record['window_rgb_sha256'], 'wrong XOS pixels: ' + name)
    return frames


startup = linux.bootstrap + b'''busybox sha256sum /bin/x11_pair /lib64/ld-linux-x86-64.so.2
for file in libc.so.6 libXau.so.6 libXdmcp.so.6 libxcb.so.1 libbsd.so.0 libmd.so.0; do
    busybox sha256sum "/lib/x86_64-linux-gnu/$file"
done
''' + linux.start_xvfb + b'''    cd /tmp || exit 1
    busybox timeout 60 /bin/x11_control
    echo LINUX_RESULT "$?"
    busybox sha256sum ''' + b' '.join((name + '.rgb').encode() for name in stages) + b'\n' + linux.stop_xvfb


def check_linux(text, cpus, files, frames):
    lines = text.splitlines()
    require('5.15.0-25-generic' in text and 'x86_64 GNU/Linux' in text and
            f'LINUX_CPUS {cpus}' in lines, 'wrong Linux reference')
    for name, value in files.items():
        require(lines.count(f'{digest(value)}  /{name}') == 1, 'Linux client input changed: ' + name)
    require([line for line in lines if line.startswith('MWH_PAIR_')] == markers, 'wrong Linux client sequence')
    events = [f'LINUX_PAIR_FRAME {name} {len(order)} {order[-1:] or "-"}' for name, (_, order) in stages.items()]
    events += ['LINUX_PAIR_PASS', 'LINUX_RESULT 0']
    events += [f'{frames[name]}  {name}.rgb' for name in stages]
    events.append('LINUX_TEST_DONE')
    require([line for line in lines if line.startswith(('LINUX_PAIR', 'LINUX_RESULT', 'LINUX_TEST')) or
             line.endswith('.rgb')] == events, 'different Xvfb stacking, geometry, input, exit or RGB')


def sources():
    paths = [Path(__file__), client, controller, lock_path, Path(xos.__file__), Path(linux.__file__),
             Path(guests.__file__), root / 'tests/mwh_linux_control_inputs.py', root / 'tests/mwh_linux_initramfs.py']
    return {str(path.relative_to(root)): sha(path) for path in paths}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'inputs', 'thread-inputs', 'x11-inputs', 'kernel', 'busybox', 'packages', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--fetch', action='store_true', help='download absent locked Ubuntu packages')
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    args.system = args.system.resolve(strict=True)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    report = {'status': 'failed', 'cpus': args.cpus, 'sources': sources(),
              'scope': 'Ubuntu libxcb, one connection, two top-level windows, XOS and Xvfb',
              'not_run': ['cross-client focus', 'nested windows', 'other visuals', 'long-duration stress']}
    try:
        report['system'] = xos.system_identity(args.system)
        report['qemu'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        inputs = bindings(args.x11_inputs, args.thread_inputs, args.inputs, client)
        built = build_probe(args.x11_inputs, args.thread_inputs, args.inputs, out / 'client', client)
        require(all(built[k] == v for k, v in inputs.items()), 'client inputs changed during build')
        receipt = out / 'client/build_receipt.json'
        report['client_receipt_sha256'] = sha(receipt)
        files = clients(args, out, inputs, built['elf_sha256'])
        report['clients'] = {name: digest(data) for name, data in files.items()}
        pixels = scenes()
        guests.boot_xos(args, out, files, report, pixels, label='pair', runner=run_xos)
        frames = report['xos_band_rgb'] = check_xos(out, report, pixels)
        xvfb = tools(args.packages, 'xvfb', args.fetch)
        guests.boot_linux(args, out, xvfb, files, report, frames, controller=controller, init=startup, checker=check_linux)
        xos.verify_system_identity(args.system, report['system'])
        require(sha(args.busybox) == busybox_sha and sha(args.kernel) == kernel_sha and
                sha(receipt) == report['client_receipt_sha256'] and
                bindings(args.x11_inputs, args.thread_inputs, args.inputs, client) == inputs and
                clients(args, out, inputs, built['elf_sha256']) == files and sources() == report['sources'] and
                check_xos(out, report, pixels) == frames and sha(out / 'linux_serial.log') == report['linux_serial_sha256'],
                'qualification inputs or results changed')
        tools(args.packages, 'xvfb')
        report['status'] = 'passed_subset'
    except BaseException as error:
        report['failure'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS Ubuntu libxcb paired top-level windows, XOS and Xvfb', args.cpus, 'vCPU')


if __name__ == '__main__':
    main()
