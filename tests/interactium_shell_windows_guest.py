#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the native MU2 launcher and test the deployed window service using PS/2 input."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from boot_smoke import Guest
from graphics_guest import start_graphics, stop_graphics
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import pump, send_bytes
from toolchain import tool
from work_disk import transfer
from xos_app import tree_receipt


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(sdk, source, binary):
    command_line = [tool('g++'), '-std=c++20', '-Os', '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
                    '-ffreestanding', '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-fno-use-cxa-atexit',
                    '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-fno-stack-protector', '-fno-pic',
                    '-fno-pie', '-mno-red-zone', '-mgeneral-regs-only', '-nostdinc++', '-I', str(sdk / 'include'),
                    str(source), '-nostdlib', '-static', '-no-pie',
                    '-Wl,--gc-sections,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                    '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), '-Wl,--start-group',
                    str(sdk / 'lib/libxos.a'), str(sdk / 'lib/libxos_loader.a'), '-Wl,--end-group', '-o', str(binary)]
    subprocess.run(command_line, check=True)
    return subprocess.check_output([command_line[0], '--version'], text=True).splitlines()[0]


def exercise(guest, out, report):
    def expect(marker):
        found = guest.expect_any((marker, b'MU2_FAIL', b'kind=faulted'), start=begin, timeout=60)
        if found != marker:
            pump(guest, .3)
            raise AssertionError(bytes(guest.output[-650:]))

    def key(code, down):
        guest.qmp('input-send-event', {'events': [{'type': 'key', 'data': {
            'down': down, 'key': {'type': 'qcode', 'data': code}}}]})
        pump(guest, .06)

    def capture(stage, checks):
        path = out / (stage + '.ppm')
        header = b'P6\n800 600\n255\n'
        until = time.monotonic() + 8
        while True:
            guest.qmp('screendump', {'filename': str(path)})
            image = path.read_bytes()
            if not image.startswith(header) or len(image) != len(header) + 800 * 600 * 3:
                raise AssertionError('unexpected display format')
            samples = []
            for x in checks:
                offset = len(header) + (35 * 800 + x) * 3
                samples.append(image[offset:offset + 3].hex())
            if samples == list(checks.values()):
                report['frames'][stage] = {'sha256': sha(path), 'samples': samples}
                return
            if time.monotonic() > until:
                raise AssertionError((stage, samples, checks))
            pump(guest, .1)

    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'xsh> ')
    report['initial'] = resources(guest)
    services = start_graphics(guest)
    report['services'] = resources(guest)
    begin = len(guest.output)
    send_bytes(guest, b'interactium-session /bin/mu2.elf\r')
    expect(b'MU2_READY alt_tab')
    capture('ready', {35: '228844', 85: '3344cc'})
    for code, down in [('alt', True), ('tab', True), ('tab', False), ('alt', False), ('x', True), ('x', False)]:
        key(code, down)
    expect(b'MU2_MINIMIZED')
    capture('minimized', {45: '101820', 85: '3344cc'})
    key('y', True)
    key('y', False)
    expect(b'MU2_RESTORED close_cancelled')
    capture('restored', {55: '228844', 95: '3344cc'})
    key('z', True)
    key('z', False)
    expect(b'MU2_SHELL_PASS')
    expect(b'MU2_NATIVE_PASS')
    expect(b'kind=exited code=0')
    guest.expect_supervisor(start=begin, timeout=30)
    if b'MU2_FAIL' in guest.output[begin:]:
        raise AssertionError('child check failed')
    counters = command(guest, 'interactium-resources', b'[mobius-resources]')
    for name in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
        if not re.search(rb'\b' + name.encode() + rb'=0/\d+', counters):
            raise AssertionError('unreclaimed ' + name)
    report['after_session'] = resources(guest)
    stop_graphics(guest, *services)
    report['final'] = resources(guest)
    if report['services'] != report['after_session'] or report['initial'] != report['final']:
        raise AssertionError('resource recovery mismatch')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, out = args.system.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    source = ROOT / 'tests/fixtures/interactium_shell_windows.cpp'
    sdk = system / 'sdk'
    manifest_path = system / 'manifest.json'
    image = system / 'xos-install.iso'
    manifest = json.loads(manifest_path.read_bytes())
    digest = tree_receipt(sdk)[0]
    inputs = {path: sha(path) for path in (Path(__file__), source, manifest_path)}
    binary = out / 'mu2.elf'

    def verify():
        if any(sha(path) != expected for path, expected in inputs.items()) or tree_receipt(sdk)[0] != digest:
            raise ValueError('qualification inputs changed')
        for name, expected in manifest['sources'].items():
            if sha(ROOT / name) != expected:
                raise ValueError('system source mismatch: ' + name)
        for name, artifact in manifest['artifacts'].items():
            if sha(system / name) != artifact['sha256']:
                raise ValueError('system artifact mismatch: ' + name)
        for root, name in [('shared', 'interactium_abi.hpp'), ('user', 'interactium_client.hpp'),
                           ('shared', 'interactium_control_abi.hpp'), ('user', 'interactium_control.hpp')]:
            if sha(ROOT / 'src' / root / 'include/xos' / name) != sha(sdk / 'include/xos' / name):
                raise ValueError('SDK header mismatch: ' + name)

    report = {'status': 'failed', 'frames': {}, 'build_id': manifest['build_id'], 'iso_sha256': sha(image),
              'system_manifest_sha256': inputs[manifest_path], 'sdk_tree_sha256': digest,
              'runner_sha256': inputs[Path(__file__)], 'fixture_sha256': inputs[source]}
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    try:
        verify()
        report['compiler'] = build(sdk, source, binary)
        report['elf_sha256'] = sha(binary)
        with TemporaryDirectory(dir=out) as temp:
            disk = Path(temp) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            transfer(disk, 'import', '/bin/mu2.elf', binary)
            guest = Guest(image, 'mu2', work_disk=disk, log_dir=out)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, out, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha(out / 'mu2_serial.log')
        verify()
        if sha(binary) != report['elf_sha256']:
            raise ValueError('fixture changed during run')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS native MU2 admission, Alt+Tab, minimize, restore, cancel and accept close, stale ID, cleanup')


if __name__ == '__main__':
    main()
