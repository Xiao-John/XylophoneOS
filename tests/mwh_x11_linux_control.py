#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replay an XOS XCB guest's unmodified client in an isolated Ubuntu/Xvfb guest."""
import argparse
import json
import os
from pathlib import Path, PurePosixPath
import re
import stat
import subprocess
import sys
from tempfile import TemporaryDirectory

from PIL import Image
from mwh_linux_initramfs import newc
from mwh_process_linux_control import busybox_sha, kernel_sha

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'scripts'))
from glibc_g1_probe import clean_build_environment
from prepare_mwh_x11_inputs import bindings, require, sha
from mwh_linux_control_inputs import digest, lock_path, tools

fixtures = root / 'tests/fixtures/mwh'
driver = fixtures / 'x11_control.c'
library = 'lib/x86_64-linux-gnu/'
modes = {'path': 'PATH', 'display': 'ABSTRACT'}
geometry = {'red': (96, 88, 320, 200), 'green': (96, 88, 320, 200),
            'image': (96, 88, 320, 200), 'moved': (427, 46, 320, 200),
            'cleared': (52, 32, 413, 245), 'wide': (52, 32, 413, 245),
            'compact': (52, 32, 239, 151)}


def client_markers(peer):
    return ['MWH_X11_PEER_' + peer, 'MWH_X11_XCB_CONNECTED', 'MWH_X11_EXPOSE_RED',
            'MWH_X11_KEY_A_GREEN', 'MWH_X11_PUT_IMAGE', 'MWH_X11_MOVE_PRESERVED',
            'MWH_X11_BUTTON_PRESS', 'MWH_X11_DRAG_RELEASE', 'MWH_X11_RESIZE_CLEAR',
            'MWH_X11_REDRAW_WIDE', 'MWH_X11_REDRAW_COMPACT', 'MWH_X11_CHORD_RELEASED', 'MWH_X11_DESTROYED',
            'MWH_X11_PROBE_PASS']


def compile_driver(temp, files, headers, xcb, runtime, source=driver):
    """Compile only the Linux reference driver. The client comes from XOS."""
    env, _ = clean_build_environment(os.environ)
    cc = 'x86_64-elf-gcc'

    def query(option):
        return subprocess.check_output([cc, option], text=True, env=env).strip()

    includes = temp / 'include'
    (includes / 'xcb').mkdir(parents=True)
    (includes / 'xcb/xtest.h').write_bytes(files.pop('usr/include/xcb/xtest.h'))
    xtest = temp / 'libxcb-xtest.so.0'
    xtest.write_bytes(files[library + xtest.name])
    system = headers / 'sysroot/usr'
    crt = system / library
    api = xcb / 'sysroot/usr/include'
    libxcb, libc = xcb / 'rootfs' / library, runtime / 'rootfs' / library
    search = ':'.join(str(path) for path in (libxcb, libc, runtime / 'rootfs/lib64'))
    obj, exe = temp / 'control.o', temp / 'x11_control'
    subprocess.run([cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-fPIE', '-fno-stack-protector',
                    '-nostdinc', '-isystem', api, '-isystem', api / 'xcb', '-isystem', includes,
                    '-isystem', system / 'include', '-isystem', system / 'include/x86_64-linux-gnu',
                    '-isystem', query('-print-file-name=include'), '-c', source, '-o', obj], env=env, check=True)
    subprocess.run([cc, '-nostdlib', '-pie', '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                    '-Wl,--dynamic-linker,/lib64/ld-linux-x86-64.so.2', '-Wl,-rpath-link,' + search,
                    crt / 'Scrt1.o', crt / 'crti.o', obj, xtest, libxcb / 'libxcb.so.1', libc / 'libc.so.6',
                    crt / 'libc_nonshared.a', query('-print-libgcc-file-name'), crt / 'crtn.o', '-o', exe],
                   env=env, check=True)
    files['bin/x11_control'] = exe.read_bytes()
    return query('--version').splitlines()[0]


bootstrap = b'''#!/bin/sh
export PATH=/bin:/usr/bin DISPLAY=:0 HOME=/root
busybox mount -t proc proc /proc
busybox uname -a
echo LINUX_CPUS "$(busybox grep -c '^processor' /proc/cpuinfo)"
'''
start_xvfb = b'''ulimit -c 0
Xvfb :0 -ac -noreset -nolisten tcp -fp built-ins -screen 0 800x600x24 -extension GLX +extension XTEST -displayfd 3 3>/tmp/display-id &
server=$!
for i in $(busybox seq 30); do
    [ -s /tmp/display-id ] && break
    kill -0 "$server" || break
    busybox sleep 1
done
if [ "$(busybox cat /tmp/display-id)" = "0" ]; then
'''
stop_xvfb = b'''fi
kill "$server"
wait "$server"
echo LINUX_TEST_DONE
busybox poweroff -f
'''
init = bootstrap + b'''busybox sha256sum /bin/x11_probe /lib64/ld-linux-x86-64.so.2 /lib/x86_64-linux-gnu/libc.so.6 /lib/x86_64-linux-gnu/libxcb.so.1
''' + start_xvfb + b'''    for mode in path display; do
        cd /tmp/$mode || break
        echo LINUX_TEST "$mode"
        set --
        if [ "$mode" = "path" ]; then set -- --path; fi
        busybox timeout 30 /bin/x11_control /bin/x11_probe "$@"
        echo LINUX_RESULT "$mode" "$?"
        busybox sha256sum red.rgb green.rgb image.rgb moved.rgb cleared.rgb wide.rgb compact.rgb
    done
''' + stop_xvfb


def initramfs(files, startup=init):
    archive = newc()
    directories = {'dev', 'proc', 'sys', 'tmp', 'run', 'root', 'var/lib/xkb', 'var/run', 'var/log',
                   'tmp/.X11-unix', 'tmp/.XIM-unix', 'tmp/path', 'tmp/display', 'usr/share/fonts'}
    for name in list(directories) + list(files):
        directories.update(str(p) for p in PurePosixPath(name).parents if p.parts)
    for name in sorted(directories):
        archive.add(name, stat.S_IFDIR | (0o1777 if name.startswith('tmp') else 0o755))
    for name, device in {'console': (5, 1), 'null': (1, 3), 'zero': (1, 5),
                         'random': (1, 8), 'urandom': (1, 9)}.items():
        archive.add('dev/' + name, stat.S_IFCHR | 0o600, device=device)
    archive.add('bin/sh', stat.S_IFLNK | 0o777, b'busybox')
    for name, data in sorted(files.items()):
        archive.add(name, stat.S_IFREG | 0o755, data)
    archive.add('init', stat.S_IFREG | 0o755, startup)
    return archive.bytes()


def reference(guest, expected):
    """Bind the actual ELF and re-read every corresponding XOS scanout crop."""
    report = json.loads((guest / 'report.json').read_bytes())
    require(report['status'] == 'passed_subset' and report['cpus'] in (1, 4), 'incomplete XOS guest')
    receipt_path = guest / 'linux/build_receipt.json'
    receipt = json.loads(receipt_path.read_bytes())
    require(sha(receipt_path) == report['build_receipts']['linux'] and
            all(receipt[k] == v for k, v in expected.items()), 'XOS Linux build inputs differ')
    require(sha(guest / 'linux/x11_probe.elf') == report['probe_sha256'] == receipt['elf_sha256'] and
            sha(guest / 'native/mwh.elf') == report['native_sha256'], 'XOS ELF changed')
    serial = guest / 'x11_serial.log'
    require(sha(serial) == report['serial_sha256'], 'XOS serial changed')
    # The launcher can reject a missing delegation before the supervisor
    # finishes its multi-write loader line. Keep the original serial intact
    # and accept only this precise prefix on that one diagnostic.
    markers = [re.sub(r'^\[loader\] started pid=[0-9]+ file=(?=MWH_X11_LAUNCHER_DENIED -1$)', '', line)
               for line in serial.read_text(errors='replace').splitlines() if 'MWH_X11_' in line]
    require(markers == ['MWH_X11_LAUNCHER_DENIED -1', 'MWH_X11_DISABLED'] +
            [line for peer in modes.values() for line in client_markers(peer)], 'wrong XOS XCB sequence')
    frames = {}
    for mode in modes:
        command = 'interactium-session /bin/mwh --x11 /bin/x11_probe' + (' --path' if mode == 'path' else '')
        case, = [item for item in report['checks'] if item['entry'] == command]
        calls = case['transport_syscalls']
        require(case['status'] == 'passed' and calls['getsockname'] and calls['getpeername'] >= 2 and
                not {51, 52}.intersection(case['unsupported_syscalls']), 'missing socket name support: ' + mode)
        for state, (x, y, w, h) in geometry.items():
            name = mode + '_' + state
            frame, = [f for f in case['frames'] if f['frame'] == name]
            path = guest / (name + '.png')
            require(sha(path) == frame['sha256'] and frame['geometry'] == [x, y, w, h],
                    'changed XOS scanout or geometry: ' + name)
            with Image.open(path) as image:
                require(image.mode == 'RGB' and image.size == (800, 600), 'wrong XOS scanout format')
                frames[name] = digest(image.crop((x, y, x + w, y + h)).tobytes())
            require(frames[name] == frame['window_rgb_sha256'], 'wrong XOS window crop: ' + name)
    return report, frames


def check_log(text, cpus, files, frames):
    lines = text.splitlines()
    require('5.15.0-25-generic' in text and 'x86_64 GNU/Linux' in text and f'LINUX_CPUS {cpus}' in lines,
            'wrong reference kernel or CPU count')
    for name in ('bin/x11_probe', 'lib64/ld-linux-x86-64.so.2', library + 'libc.so.6', library + 'libxcb.so.1'):
        require(f'{digest(files[name])}  /{name}' in lines, 'Linux loaded a different file: ' + name)
    tests = [line for line in lines if line.startswith(('LINUX_TEST', 'LINUX_RESULT '))]
    require(tests == ['LINUX_TEST path', 'LINUX_RESULT path 0', 'LINUX_TEST display',
                      'LINUX_RESULT display 0', 'LINUX_TEST_DONE'], 'missing or failed Xvfb control')
    for mode, peer in modes.items():
        start = lines.index('LINUX_TEST ' + mode)
        end = lines.index('LINUX_TEST display' if mode == 'path' else 'LINUX_TEST_DONE')
        section = lines[start:end]
        markers = [line for line in section if line.startswith(('MWH_X11_', 'LINUX_XCB_CONTROL_'))]
        require(markers == client_markers(peer) + ['LINUX_XCB_CONTROL_PASS'],
                'wrong Xvfb client sequence: ' + mode)
        sizes = [line.split()[:4] for line in section if line.startswith('LINUX_FRAME ')]
        require(sizes == [['LINUX_FRAME', state + '.rgb', f'{x}x{y}', f'{w}x{h}']
                          for state, (x, y, w, h) in geometry.items()], 'wrong Xvfb geometry: ' + mode)
        for state in geometry:
            require(section.count(f'{frames[mode + "_" + state]}  {state}.rgb') == 1,
                    'different Xvfb and XOS pixels: ' + mode + '_' + state)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('guest', 'inputs', 'thread-inputs', 'x11-inputs', 'kernel', 'busybox', 'packages', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--fetch', action='store_true', help='download absent locked Ubuntu control packages')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'runner_sha256': sha(Path(__file__)), 'driver_sha256': sha(driver),
              'tool_reader_sha256': sha(root / 'tests/mwh_linux_control_inputs.py'),
              'writer_sha256': sha(root / 'tests/mwh_linux_initramfs.py'), 'tools_lock_sha256': sha(lock_path),
              'guest_report_sha256': sha(args.guest / 'report.json'), 'kernel_sha256': kernel_sha}
    try:
        expected = bindings(args.x11_inputs, args.thread_inputs, args.inputs)
        guest, frames = reference(args.guest, expected)
        cpus = guest['cpus']
        report.update(cpus=cpus, system=guest['system'], probe_sha256=guest['probe_sha256'],
                      native_sha256=guest['native_sha256'], xos_window_rgb=frames,
                      qemu=subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0])
        with TemporaryDirectory(prefix='mwh_xvfb_') as temporary:
            temp = Path(temporary)
            files = tools(args.packages, 'xvfb', args.fetch)
            report['compiler'] = compile_driver(temp, files, args.thread_inputs, args.x11_inputs, args.inputs)
            files['bin/busybox'] = args.busybox.read_bytes()
            files['bin/x11_probe'] = (args.guest / 'linux/x11_probe.elf').read_bytes()
            require(digest(files['bin/busybox']) == busybox_sha and sha(args.kernel) == kernel_sha and
                    digest(files['bin/x11_probe']) == guest['probe_sha256'], 'wrong Linux reference input')
            for base, key in ((args.x11_inputs, 'x11_files'), (args.inputs, 'runtime_files')):
                for name, value in expected[key].items():
                    if name.startswith('rootfs/'):
                        data = (base / name).read_bytes()
                        require(digest(data) == value, 'changed client library: ' + name)
                        files[name.removeprefix('rootfs/')] = data
            archive = temp / 'initrd.cpio'
            archive.write_bytes(initramfs(files))
            report.update(initramfs_sha256=sha(archive), control_sha256=digest(files['bin/x11_control']))
            command = ['qemu-system-x86_64', '-machine', 'pc,accel=tcg', '-cpu', 'max',
                       '-m', '384M', '-smp', str(cpus), '-kernel', str(args.kernel), '-initrd', str(archive),
                       '-append', 'console=ttyS0 panic=-1 quiet loglevel=3 random.trust_cpu=on',
                       '-no-reboot', '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-nic', 'none']
            log = out / 'serial.log'
            with log.open('wb') as stream:
                subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=180, check=True)
            report['serial_sha256'] = sha(log)
            check_log(log.read_text(errors='replace'), cpus, files, frames)
        require(sha(args.busybox) == busybox_sha and
                bindings(args.x11_inputs, args.thread_inputs, args.inputs) == expected and
                reference(args.guest, expected) == (guest, frames) and sha(args.kernel) == kernel_sha and
                sha(Path(__file__)) == report['runner_sha256'] and
                sha(root / 'tests/mwh_linux_initramfs.py') == report['writer_sha256'] and
                sha(root / 'tests/mwh_linux_control_inputs.py') == report['tool_reader_sha256'] and
                sha(driver) == report['driver_sha256'] and sha(lock_path) == report['tools_lock_sha256'] and
                sha(args.guest / 'report.json') == report['guest_report_sha256'], 'control inputs changed')
        report['status'] = 'passed_subset'
    except BaseException as error:
        report['failure'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS Xvfb and XOS path/display, ZPixmap, move, drag and resize', cpus, 'vCPU')


if __name__ == '__main__':
    main()
