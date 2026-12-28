#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run Ubuntu's unmodified xwud in XOS and Xvfb, compare every displayed RGB pixel."""
import argparse
from collections import Counter
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tarfile
from tempfile import TemporaryDirectory
import urllib.request

from PIL import Image
import mwh_x11_guest as xos
import mwh_x11_linux_control as linux
from mwh_linux_control_inputs import digest, lock_path, tools
from mwh_process_linux_control import kernel_sha, busybox_sha
from prepare_mwh_x11_inputs import bindings, require, sha
from release_inputs import canonical_relative, regular_sha256

root = Path(__file__).resolve().parents[1]
fixtures = root / 'tests/fixtures/mwh'
lock_file = fixtures / 'x11_xwud_inputs.json'
driver = fixtures / 'x11_xwud_control.c'
modes = {'normal': (40, 42, 320, 200), 'scaled': (352, 24, 400, 250)}
application = 'interactium-session /bin/mwh --x11 /bin/xwud'
libx11 = linux.library + 'libX11.so.6'


def viewer(packages, fetch, lock, xvfb):
    """Extract just the original executable. Xvfb uses the same Ubuntu Xlib."""
    records = lock['packages']
    lib = records['libx11-6']
    server = json.loads(lock_path.read_bytes())['xvfb']['libx11-6']
    require(all(lib[key] == server[key] for key in ('version', 'path', 'bytes', 'sha256', 'copyright_sha256'))
            and lib['target'] == libx11 and server['members'][libx11] == lib['source'], 'Xlib input mismatch')
    for item in records.values():
        require(regular_sha256(root, item['notice']) == item['notice_sha256'], 'notice changed')
    record = records['x11-apps']
    source = canonical_relative(record['path'])
    package = packages / source.name
    size = record['bytes']
    require(0 < size <= 16 * 1024 * 1024, 'invalid x11-apps size')
    if fetch and not package.exists():
        with urllib.request.urlopen(lock['origin'] + str(source), timeout=90) as response:
            data = response.read(size + 1)
        require(len(data) == size and digest(data) == record['sha256'], 'changed x11-apps download')
        with package.open('xb') as stream:
            stream.write(data)
    require(regular_sha256(packages, source.name) == record['sha256'] and package.stat().st_size == size,
            'missing or changed x11-apps')
    compressed = subprocess.check_output(['ar', 'p', package, 'data.tar.zst'])
    unpacked = subprocess.check_output(['zstd', '-dc'], input=compressed)
    with tarfile.open(fileobj=io.BytesIO(unpacked)) as archive:
        notice = archive.getmember('./usr/share/doc/x11-apps/copyright')
        require(notice.isreg() and digest(archive.extractfile(notice).read()) == record['copyright_sha256'],
                'changed x11-apps notice')
        binary = archive.getmember('./' + record['source'])
        require(binary.isreg() and record['target'] == 'bin/xwud', 'invalid xwud package member')
        files = {'bin/xwud': archive.extractfile(binary).read(), libx11: xvfb[libx11]}
    for item in records.values():
        data = files[item['target']]
        require({'bytes': len(data), 'sha256': digest(data)} == item['member'], 'changed ' + item['target'])
    return files


def picture(lock):
    """Generate a 24-bit ZPixmap XWD and calculate independent source and scaled RGB oracles."""
    image = lock['screenshot']
    require(regular_sha256(root, image['path']) == image['sha256'] and
            (root / image['path']).stat().st_size == image['bytes'], 'desktop screenshot changed')
    x, y, w, h = image['crop']
    left, top, width, height = modes['normal']
    require((w, h) == (width, height) and 0 <= x <= 800 - w and 0 <= y <= 600 - h, 'unexpected crop')
    with Image.open(root / image['path']) as source:
        require(source.size == (800, 600) and source.mode == 'RGB', 'unexpected screenshot format')
        region = source.crop((x, y, x + w, y + h))
    title = b'XOS desktop\0'
    header = struct.pack('>25I', 100 + len(title), 7, 2, 24, w, h, 0, 0, 32, 0, 32, 32, w * 4,
                         4, 0xff0000, 0xff00, 0xff, 8, 256, 0, w, h, left, top, 0)
    xwd = header + title + region.tobytes('raw', 'BGRX')
    pixels = region.load()
    # At 5/4 magnification xwud uses source indices 0, 1, 1, 2, 3 for each
    # block of five destination pixels on each axis.
    scaled = bytes(c for j in range(250) for i in range(400) for c in pixels[(4 * i + 1) // 5, (4 * j + 1) // 5])
    return xwd, {'normal': region.tobytes(), 'scaled': scaled}


def prepare(args, lock, expected, xvfb):
    require(lock['version'] == 1 and lock['profile'] == 'ubuntu_jammy_amd64_xwud' and
            lock['origin'] == 'https://archive.ubuntu.com/ubuntu/' and
            lock['reference_lock_sha256'] == sha(lock_path) and
            all(lock[key] == expected[key] for key in ('x11_lock_sha256', 'runtime_lock_sha256')),
            'wrong Ubuntu viewer inputs')
    files = viewer(args.packages, args.fetch, lock, xvfb)
    for base, key in ((args.x11_inputs, 'x11_files'), (args.inputs, 'runtime_files')):
        for name, checksum in expected[key].items():
            if name.startswith('rootfs/'):
                data = (base / name).read_bytes()
                require(digest(data) == checksum, 'changed client library: ' + name)
                files[name.removeprefix('rootfs/')] = data
    files['view.xwd'], pixels = picture(lock)
    files['bad.xwd'] = files['view.xwd'][:4] + bytes(4) + files['view.xwd'][8:100]
    return files, pixels


def click(guest, x=80, y=66):
    def event(kind, **values):
        guest.qmp('input-send-event', {'events': [{'type': kind, 'data': values}]})
        xos.pump(guest, 0.07)

    def move(axis, distance):
        while distance:
            delta = min(80, max(-80, distance))
            event('rel', axis=axis, value=delta)
            distance -= delta

    # Clip at the top-left corner, then move to exactly the Linux control point.
    move('x', -800)
    move('y', -600)
    move('x', x)
    move('y', y)
    event('btn', button='left', down=True)
    event('btn', button='left', down=False)
    move('x', 400 - x)
    move('y', 300 - y)


def check_idle(guest, record, report):
    record['after'] = xos.reclaim(guest, report['baseline'])
    record['desktop_after'] = xos.vacant(guest)
    require(record['desktop_after'] == report['desktop_baseline'], 'desktop resources changed')
    record['status'] = 'passed'
    print('PASS', record['entry'], flush=True)


def run_xos(guest, out, report, pixels):
    processes = xos.start_desktop(guest, report)
    rejected = [('exec-driver /bin/mwh --x11 /bin/xwud -in /view.xwd', b'MWH_X11_LAUNCHER_DENIED ', 125),
                ('exec-driver /bin/mwh /bin/xwud -in /view.xwd', b'unable to open display', 1),
                (application + ' -in /bad.xwd', b'XWD file format version mismatch', 1)]
    for line, marker, code in rejected:
        record = {'entry': line, 'exit': code, 'status': 'failed'}
        report['checks'].append(record)
        reply = xos.command(guest, line, b'kind=', timeout=120)
        require(marker in reply and f'kind=exited code={code}'.encode() in reply,
                'unexpected rejection: ' + repr(reply[-1200:]))
        check_idle(guest, record, report)
    for mode, bounds in modes.items():
        line = application + ' -in /view.xwd' + (' -scale -geometry 400x250+352+24' if mode == 'scaled' else '')
        record = {'entry': line, 'mode': mode, 'exit': 0, 'status': 'failed'}
        report['checks'].append(record)
        start = len(guest.output)
        xos.send_bytes(guest, line.encode() + b'\r')
        xos.wait_for(guest, start, b'MWH_POLL_PARKED ', timeout=120)
        record['frame'] = xos.capture(guest, out, mode, bounds, xos.window_scene(bounds, pixels[mode]),
                                      start=start, timeout=90)
        require(record['frame']['window_rgb_sha256'] == digest(pixels[mode]), 'XOS crop mismatch')
        require(b'xsh> ' not in guest.output[start:], 'viewer exited before input')
        active = len(guest.output)
        if mode == 'normal':
            click(guest)
        else:
            xos.key(guest, 'q')
        guest.expect(b'xsh> ', start=active, timeout=60)
        reply = bytes(guest.output[start:])
        for marker in (b'MWH_TARGET_CODE 0', b'MWH_TARGET_OUTCOME 1', b'kind=exited code=0'):
            require(marker in reply, 'target, broker or launcher failed: ' + repr(reply[-1200:]))
        require(b'MWH_POLL_WAKE ' in guest.output[active:], 'no input wakeup')
        calls = Counter(map(int, re.findall(rb'MWH_SYSCALL (\d+)\r?\n', reply)))
        require(all(calls[number] for number in (41, 42, 20, 47, 7)), 'missing Xlib transport calls')
        record['transport_syscalls'] = {op: calls[n] for op, n in
                                        [('socket', 41), ('connect', 42), ('writev', 20), ('recvmsg', 47), ('poll', 7)]}
        record['unsupported_syscalls'] = sorted(set(map(int, re.findall(rb'MWH_UNSUPPORTED syscall=(\d+)', reply))))
        record['closed'] = xos.capture(guest, out, mode + '_closed', bounds, xos.expected_scene('closed'))
        check_idle(guest, record, report)
    xos.stop_desktop(guest, report, processes)


def boot_xos(args, out, files, report, pixels, *, label='xwud', runner=run_xos):
    native = xos.build(args.system, out / 'native')
    receipt = json.loads((out / 'native/build_receipt.json').read_bytes())
    report.update(native_sha256=sha(native), build_receipt_sha256=sha(out / 'native/build_receipt.json'))
    require(receipt['elf_sha256'] == report['native_sha256'], 'unexpected MWH binary')
    with TemporaryDirectory(prefix='mwh_' + label + '_') as temporary:
        temp = Path(temporary)
        disk = temp / 'work.img'
        xos.create_fat32(disk, 512)
        for name in ('/bin', '/mwh', '/mwh/rootfs', '/mwh/rootfs/bin', '/mwh/rootfs/lib',
                     '/mwh/rootfs/lib/x86_64-linux-gnu', '/mwh/rootfs/lib64'):
            xos.transfer(disk, 'mkdir', name)
        xos.transfer(disk, 'import', '/bin/mwh', native)
        for name, data in files.items():
            source = temp / 'input'
            source.write_bytes(data)
            xos.transfer(disk, 'import', '/mwh/rootfs/' + name, source)
        report['disk_sha256'] = sha(disk)
        guest = xos.Guest(args.system / 'xos-install.iso', label, work_disk=disk, log_dir=out, cpus=args.cpus)
        try:
            runner(guest, out, report, pixels)
        finally:
            guest.close()
            report['serial_sha256'] = sha(out / (label + '_serial.log'))
    require(all(sha(root / name) == value for name, value in receipt['sources'].items()) and
            sha(out / 'native/build_receipt.json') == report['build_receipt_sha256'] and
            sha(native) == report['native_sha256'], 'MWH sources, receipts or binary changed')


startup = linux.bootstrap + b'''busybox sha256sum /bin/xwud /view.xwd /bad.xwd /lib64/ld-linux-x86-64.so.2
for file in libc.so.6 libX11.so.6 libXau.so.6 libXdmcp.so.6 libxcb.so.1 libbsd.so.0 libmd.so.0; do
    busybox sha256sum "/lib/x86_64-linux-gnu/$file"
done
''' + linux.start_xvfb + b'''    /bin/xwud -version
    /bin/xwud -in /bad.xwd
    echo LINUX_REJECT "$?"
    for mode in normal scaled; do
        busybox mkdir /tmp/$mode
        cd /tmp/$mode || break
        echo LINUX_TEST "$mode"
        busybox timeout 30 /bin/x11_control "$mode"
        echo LINUX_RESULT "$mode" "$?"
        busybox sha256sum window.rgb
    done
''' + linux.stop_xvfb


def check_linux(text, cpus, clients, frames):
    lines = text.splitlines()
    require('5.15.0-25-generic' in text and 'x86_64 GNU/Linux' in text and
            f'LINUX_CPUS {cpus}' in lines and 'xwud 1.0.5' in lines, 'wrong Linux reference')
    for name, value in clients.items():
        require(lines.count(f'{digest(value)}  /{name}') == 1, 'Linux input changed: ' + name)
    require(text.count('XWD file format version mismatch') == 1, 'missing bad XWD rejection')
    expected = ['LINUX_REJECT 1']
    for mode, (x, y, w, h) in modes.items():
        action = 'click' if mode == 'normal' else 'key'
        expected.extend([f'LINUX_TEST {mode}', f'LINUX_XWUD_FRAME {x} {y} {w} {h} xwud: XOS desktop',
                         f'LINUX_XWUD_PASS {action}', f'LINUX_RESULT {mode} 0', f'{frames[mode]}  window.rgb'])
    expected.append('LINUX_TEST_DONE')
    require([line for line in lines if line.startswith(('LINUX_REJECT', 'LINUX_TEST', 'LINUX_XWUD', 'LINUX_RESULT'))
             or line.endswith('  window.rgb')] == expected, 'different Xvfb geometry, input, exit or RGB')


def check_xos(out, report, pixels):
    require(report['initial'] == report['final'] and [case['exit'] for case in report['checks']] == [125, 1, 1, 0, 0]
            and all(value[0] == 0 for value in report['desktop_baseline'].values()) and
            sha(out / 'xwud_serial.log') == report['serial_sha256'], 'incomplete XOS run')
    for item in report['checks']:
        require(item['status'] == 'passed' and item['after'] == report['baseline'] and
                item['desktop_after'] == report['desktop_baseline'], 'incomplete XOS case')
    frames = {}
    for mode, bounds in modes.items():
        case, = [item for item in report['checks'] if item.get('mode') == mode]
        calls = case['transport_syscalls']
        require(all(calls[name] > 0 for name in ('socket', 'connect', 'writev', 'recvmsg', 'poll')),
                'missing Xlib transport evidence')
        for stage in ('frame', 'closed'):
            frame = case[stage]
            png = out / (mode + ('' if stage == 'frame' else '_closed') + '.png')
            require(frame['file'] == png.name and sha(png) == frame['sha256'] and tuple(frame['geometry']) == bounds,
                    'changed XOS scanout or bounds: ' + mode)
            x, y, w, h = bounds
            expected = pixels[mode] if stage == 'frame' else bytes.fromhex('273342') * w * h
            with Image.open(png) as image:
                require(image.mode == 'RGB' and image.size == (800, 600) and
                        image.crop((0, 0, 800, 288)).tobytes() == xos.window_scene(bounds, expected),
                        'wrong desktop or window pixels: ' + mode)
                rgb = digest(image.crop((x, y, x + w, y + h)).tobytes())
            require(rgb == frame['window_rgb_sha256'], 'changed crop: ' + mode)
            if stage == 'frame':
                frames[mode] = rgb
    return frames


def boot_linux(args, out, files, clients, report, frames, *, controller=driver, init=startup, checker=check_linux):
    with TemporaryDirectory(prefix='mwh_xvfb_') as temporary:
        temp = Path(temporary)
        report['compiler'] = linux.compile_driver(temp, files, args.thread_inputs, args.x11_inputs,
                                                  args.inputs, source=controller)
        files['bin/busybox'] = args.busybox.read_bytes()
        require(digest(files['bin/busybox']) == busybox_sha and sha(args.kernel) == kernel_sha,
                'wrong Linux reference kernel or BusyBox')
        files.update(clients)
        archive = temp / 'initrd.cpio'
        archive.write_bytes(linux.initramfs(files, init))
        report.update(initramfs_sha256=sha(archive), control_sha256=digest(files['bin/x11_control']),
                      kernel_sha256=kernel_sha, busybox_sha256=busybox_sha)
        command = ['qemu-system-x86_64', '-machine', 'pc,accel=tcg', '-cpu', 'max',
                   '-m', '384M', '-smp', str(args.cpus), '-kernel', str(args.kernel), '-initrd', str(archive),
                   '-append', 'console=ttyS0 panic=-1 quiet loglevel=3 random.trust_cpu=on',
                   '-no-reboot', '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-nic', 'none']
        serial = out / 'linux_serial.log'
        with serial.open('wb') as stream:
            subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=240, check=True)
        report['linux_serial_sha256'] = sha(serial)
        checker(serial.read_text(errors='replace'), args.cpus, clients, frames)


def sources():
    paths = [Path(__file__), driver, lock_file, lock_path, Path(xos.__file__), Path(linux.__file__),
             root / 'tests/mwh_linux_control_inputs.py', root / 'tests/mwh_linux_initramfs.py']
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
    report = {'status': 'failed', 'cpus': args.cpus, 'checks': [], 'sources': sources(),
              'scope': 'Ubuntu xwud 1.0.5, TrueColor XWD, click and keyboard close, XOS and Xvfb',
              'not_run': ['other visuals', 'window managers', 'other Xlib applications', 'long-duration stress']}
    try:
        report['system'] = xos.system_identity(args.system)
        report['qemu'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        expected = bindings(args.x11_inputs, args.thread_inputs, args.inputs)
        xvfb = tools(args.packages, 'xvfb', args.fetch)
        lock = json.loads(lock_file.read_bytes())
        clients, pixels = prepare(args, lock, expected, xvfb)
        report['clients'] = {name: digest(data) for name, data in clients.items()}
        boot_xos(args, out, clients, report, pixels)
        frames = report['xos_window_rgb'] = check_xos(out, report, pixels)
        boot_linux(args, out, xvfb, clients, report, frames)
        xos.verify_system_identity(args.system, report['system'])
        require(sha(args.busybox) == busybox_sha and sha(args.kernel) == kernel_sha and
                bindings(args.x11_inputs, args.thread_inputs, args.inputs) == expected and sources() == report['sources']
                and check_xos(out, report, pixels) == frames and
                sha(out / 'linux_serial.log') == report['linux_serial_sha256'] and
                prepare(args, lock, expected, tools(args.packages, 'xvfb')) == (clients, pixels),
                'qualification inputs or results changed')
        report['status'] = 'passed_subset'
    except BaseException as error:
        report['failure'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS unmodified Ubuntu xwud, normal and scaled, XOS and Xvfb', args.cpus, 'vCPU')


if __name__ == '__main__':
    main()
