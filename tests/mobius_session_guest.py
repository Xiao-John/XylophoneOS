#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the production MU1 controller with a native desktop and three window clients."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / 'src/ports/aurora_desktop'
FIXTURES = ROOT / 'tests/fixtures/mobius_session'
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import pump, send_bytes
from toolchain import tool, X86_FLAGS
from work_disk import transfer
from xos_app import tree_receipt


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def build(sdk, out, report, fault_child=False, *, lifetime=False):
    cc = tool('g++')
    report['compiler'] = subprocess.check_output([cc, '--version'], text=True).splitlines()[0]
    report['build_commands'] = []
    def run(args):
        command_line = list(map(str, args))
        report['build_commands'].append(command_line)
        subprocess.run(command_line, check=True)

    def compile_elf(name, source, startup, libraries):
        target = out / (name + '.elf')
        fixture_flags = ['-DXOS_MU1_FIXTURE_FAULT'] if fault_child and source.parent == FIXTURES else []
        if lifetime and source == FIXTURES / 'desktop.cpp':
            fixture_flags.append('-DXOS_MU1_FIXTURE_HOLD')
        run([cc, *fixture_flags, '-std=c++20', '-Os', '-ffreestanding', '-fno-builtin', '-nostdinc++',
             '-fno-exceptions', '-fno-rtti', '-fno-stack-protector', '-fno-threadsafe-statics',
             '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-fno-pic', '-fno-pie',
             *X86_FLAGS, '-I', sdk / 'include', '-I', out, source, '-nostdlib', '-static',
             '-no-pie', '-Wl,--gc-sections,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
             '-T', sdk / 'user.ld', sdk / startup, '-Wl,--start-group',
             *[sdk / 'lib' / lib for lib in libraries], '-lgcc', '-Wl,--end-group', '-o', target])
        run([tool('objcopy'), '--strip-debug', target])
        return target

    desktop = compile_elf('desktop', FIXTURES / 'desktop.cpp', 'crt0.o', ['libxos.a'])
    app = compile_elf('app', FIXTURES / 'app.cpp', 'crt0.o', ['libxos.a'])
    pins = out / 'mobius_session_pins.hpp'
    run([sys.executable, PORT / 'session_pins.py', '--output', pins, '--desktop', desktop,
         '--notes', app, '--clarke', app, '--studio', app, '--demo', app])
    controller = compile_elf('session', PORT / 'session.cpp', 'crt0_posix.o',
                             ['libxos.a', 'libxos_loader.a', 'libc.a', 'libm.a'])
    # Change one unused byte at the end of EI_PAD while preserving ELF size.
    # The controller pins the original app and must reject this image.
    changed = bytearray(app.read_bytes())
    changed[15] ^= 1
    mismatched = out / 'changed_demo.elf'
    mismatched.write_bytes(changed)
    artifacts = [desktop, app, controller, pins, mismatched]
    if lifetime:
        artifacts.append(compile_elf('owner', FIXTURES / 'lifetime_owner.cpp', 'crt0_posix.o',
                                      ['libxos.a', 'libxos_loader.a', 'libc.a', 'libm.a']))
    report['compiled'] = {p.name: sha(p) for p in artifacts}
    return {'/usr/bin/session.elf': controller, '/usr/bin/mobius.elf': desktop,
            '/usr/bin/notes.elf': app, '/usr/bin/clarke.elf': app, '/bin/studio.elf': app,
            '/usr/bin/qt_demo.elf': mismatched}


def restored(guest, expected):
    for _ in range(30):
        actual = resources(guest)
        if actual == expected:
            return actual
        pump(guest, .1)
    raise AssertionError(f'resources {actual}, expected {expected}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', required=True, type=Path, help='system build with original ISO, SDK and manifest')
    parser.add_argument('--output', required=True, type=Path, help='fresh result directory')
    parser.add_argument('--fault-child', action='store_true', help='exercise guest fault reporting and surviving windows')
    parser.add_argument('--rounds', type=int, default=1, help='complete sessions on the same boot (default 1)')
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error('--rounds must be positive')
    system, out = args.system.resolve(strict=True), args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    sdk = system / 'sdk'
    disk = None
    guest = None
    report = {'status': 'failed', 'profile': 'native MU1 fixtures and production controller via xsh'}
    try:
        manifest = json.loads((system / 'manifest.json').read_bytes())
        image = system / 'xos-install.iso'
        sdk_hash, sdk_files = tree_receipt(sdk)
        for name, actual in {image.name: sha(image), **{'sdk/' + k: v for k, v in sdk_files.items()}}.items():
            if manifest['artifacts'][name]['sha256'] != actual:
                raise ValueError('system manifest mismatch ' + name)
        inputs = [Path(__file__).resolve(), *sorted(FIXTURES.glob('*')),
                  *[PORT / f for f in ('session.cpp', 'session_channel.hpp', 'session_wire.hpp',
                                       'session_legacy.hpp', 'session_model.hpp', 'session_pins.py')]]
        report.update(system_build_id=manifest['build_id'], iso_sha256=sha(image),
                      system_manifest_sha256=sha(system / 'manifest.json'), sdk_tree_sha256=sdk_hash,
                      sources={str(p.relative_to(ROOT)): sha(p) for p in inputs})
        report['fault_child'] = args.fault_child
        files = build(sdk, out, report, args.fault_child)
        os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
        with tempfile.TemporaryDirectory(prefix='mu1_guest_') as temp:
            disk = Path(temp) / 'work.img'
            create_fat32(disk, 512)
            for folder in ('/usr', '/usr/bin', '/bin'):
                transfer(disk, 'mkdir', folder)
            for name, artifact in files.items():
                transfer(disk, 'import', name, artifact)
            report['work_disk_sha256'] = sha(disk)
            guest = Guest(image, 'mu1', iso=True, work_disk=disk, log_dir=out)
            report['qemu'] = guest.command
            guest.expect(b'xos64> ', timeout=60)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, 'demo quiet', b'demo tasks')
            command(guest, 'audio stop', b'xsh> ')
            initial = resources(guest)
            report['initial_resources'] = initial
            started = command(guest, 'interactium-start', b'[interactium-service] ready', timeout=45)
            service = int(re.search(rb'\[interactium-start\] pid=(\d+)', started)[1])
            display = int(re.search(rb'\[display-start\] pid=(\d+)', started)[1])
            baseline = resources(guest)
            report['service_resources'] = baseline
            report['rounds'] = []
            for number in range(1, args.rounds + 1):
                attempt = {'round': number, 'status': 'failed'}
                report['rounds'].append(attempt)
                result = command(guest, 'interactium-session /usr/bin/session.elf --mu1',
                                 b'kind=', timeout=45)
                markers = ('MU1_FIXTURE_HELLO_WINDOW', 'MU1_FIXTURE_REPLAY_QUERY', 'MU1_FIXTURE_AT_CAPACITY',
                           'MU1_FIXTURE_EXIT_ISOLATED', 'MU1_FIXTURE_PIN_MISMATCH_DENIED', 'MU1_FIXTURE_PASSED',
                           'MU1_SESSION_REAPED children=2', 'kind=exited code=0')
                if args.fault_child:
                    markers += ('MU1_FIXTURE_FAULT_ISOLATED',)
                for marker in markers:
                    if marker.encode() not in result:
                        raise AssertionError(f'round {number} missing {marker}: {result!r}')
                attempt['checks'] = list(markers)
                for name in ('/usr/bin/notes.elf', '/usr/bin/clarke.elf', '/bin/studio.elf'):
                    if result.count(('MU1_FIXTURE_APP_WINDOW ' + name).encode()) != 1:
                        raise AssertionError(f'round {number} unexpected launches {name}: {result!r}')
                started_apps = re.findall(rb'MU1_APP_STARTED id=([.a-z]+) pid=(\d+) generation=(\d+)', result)
                if [app for app, _, _ in started_apps] != [b'xos.notes', b'xos.clarke', b'xos.studio']:
                    raise AssertionError(f'round {number} unexpected app set: {started_apps!r}')
                attempt['apps'] = {app.decode(): {'pid': int(pid), 'generation': int(generation)}
                                   for app, pid, generation in started_apps}
                attempt['after_logout'] = restored(guest, baseline)
                counters = command(guest, 'interactium-resources', b'[mobius-resources]')
                observed = {}
                for label in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
                    match = re.search(rb'\b' + label.encode() + rb'=(\d+)/(\d+)', counters)
                    if not match or int(match[1]) != 0:
                        raise AssertionError(f'round {number} expected {label} baseline: {counters!r}')
                    observed[label] = [int(match[1]), int(match[2])]
                attempt.update(status='passed', service_counters=observed)
            report['after_logout'] = report['rounds'][-1]['after_logout']
            for pid in (service, display):
                command(guest, f'kill {pid}', b'kill: accepted')
                command(guest, f'wait {pid}', b'kind=killed')
            report['final_resources'] = restored(guest, initial)
        if report['sources'] != {str(p.relative_to(ROOT)): sha(p) for p in inputs}:
            raise ValueError('tested source changed during run')
        report['status'] = 'passed'
    except BaseException as cause:
        report['failure'] = str(cause)
        raise
    finally:
        if guest:
            guest.close()
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS native Mobius MU1 session guest')


if __name__ == '__main__':
    main()
