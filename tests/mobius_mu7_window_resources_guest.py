#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Observe native window, process and shared-buffer reclamation separately."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
import time

import mobius_mu7_startup_guest as startup
from build_mobius_multiwindow_probe import INPUTS
from make_work_disk import create_fat32
from shell_launch_support import bind_system
from xos_app import tree_receipt
from xypm_format import load_json, require, sha_file
from xypm_image import Disk

ROOT = Path(__file__).resolve().parents[1]


def verify_inputs(system, source, fixture):
    manifest = bind_system(system, source)
    receipt = load_json(fixture / 'receipt.json')
    sdk = system / 'sdk'
    probe = fixture / 'mobius_multiwindow.elf'
    require(receipt['status'] == 'built_not_run' and receipt['libc_linked'] is False and
            receipt['client_sdk_profile'] == 'ordinary_native_no_libc', 'unexpected native fixture profile')
    require(receipt['sources'] == {name: sha_file(source / name) for name in INPUTS}, 'fixture source changed')
    require(receipt['sdk_tree_sha256'] == tree_receipt(sdk)[0], 'fixture SDK differs from system')
    require(receipt['artifacts'] == {probe.name: sha_file(probe)}, 'fixture artifact changed')
    runners = (Path(__file__), Path(startup.__file__), ROOT / 'tests/shell_launch_support.py',
               ROOT / 'tests/boot_smoke.py', ROOT / 'tests/process_smoke.py', ROOT / 'tests/task_smoke.py')
    return {'system_build_id': manifest['build_id'], 'system_manifest_sha256': sha_file(system / 'manifest.json'),
            'iso_sha256': sha_file(system / 'xos-install.iso'), 'sdk_tree_sha256': receipt['sdk_tree_sha256'],
            'fixture_receipt_sha256': sha_file(fixture / 'receipt.json'), 'probe_sha256': sha_file(probe),
            'runners': {str(p.resolve().relative_to(ROOT)): sha_file(p) for p in runners}}


def exercise(guest, report):
    guest.expect(b'xos64> ', timeout=90)
    startup.send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=90)
    startup.checked(guest, 'demo quiet', b'demo tasks')
    startup.checked(guest, 'audio stop', b'audio: service stopped')
    until = time.monotonic() + 30
    while startup.resources(guest)[1:] != [2, 0]:
        require(time.monotonic() < until, 'demo shutdown did not settle')
        startup.pump(guest, .1)
    report['base'] = startup.sample(guest, False)
    services = startup.start_services(guest)
    graphics = report['graphics'] = startup.sample(guest, True)
    require(not any(startup.occupancy(graphics)['mobius'].values()), 'busy compositor at startup')
    # xsh revokes foreground grants after wait. For a background process
    # the service detaches its ticket first and desktop_controller::prune
    # revokes it on the next admission. Every launch below must still see
    # exactly one admission row, independent of IPC grants and mappings.
    detached = {**graphics, 'mobius': {**graphics['mobius'], 'grants': 1}}
    for role, windows, ready in [('saturate', 5, b'MOBIUS_SATURATED'), ('left', 1, b'MOBIUS_READY')]:
        for repetition in range(1, 5):
            for shared in (False, True):
                start = len(guest.output)
                line = f'interactium-run --background /win.elf {role} {services[1]}' + (' shared' if shared else '')
                data = startup.checked(guest, line, b'[loader] started pid=')
                launched = re.search(rb'\[loader\] started pid=(\d+) file=/win\.elf', data)
                require(launched, 'missing client identity')
                pid = int(launched[1])
                guest.expect(ready, start=start, timeout=90)
                active = startup.sample(guest, True)
                case = {'role': role, 'round': repetition, 'shared': shared,
                        'pid': pid, 'active': active, 'retired': []}
                report['cases'].append(case)
                require(active['resources'][1] == graphics['resources'][1] + 1, 'expected one native client')
                require((b'MOBIUS_SHARED_READY' in guest.output[start:]) == shared, 'unexpected upload path')
                for key, value in [('grants', 1), ('attached', 1), ('sessions', 1),
                                   ('windows', windows), ('drawables', windows)]:
                    require(active['mobius'][key] == value, f'wrong compositor {key}')
                for key, extra in [('grants', 1), ('mappings', 2), ('backing_pages', 16), ('mapped_pages', 32)]:
                    require(active['ipc'][key] == graphics['ipc'][key] + (extra if shared else 0), f'wrong IPC {key}')
                startup.checked(guest, f'kill {pid}', b'kill: accepted')
                startup.checked(guest, f'wait {pid}', f'[wait] pid={pid} kind=killed'.encode())
                require(startup.recovered(guest, detached, case['retired']), f'not recovered after PID {pid}')
                print(role, repetition, 'shared' if shared else 'copy', pid,
                      'detached in', len(case['retired']), 'sample(s)', flush=True)
    command = f'interactium-run /win.elf shared-lifecycle {services[1]}'
    data = startup.checked(guest, command, b'MOBIUS_SHARED_LIFECYCLE_PASS role=shared-lifecycle cycles=24 retained_revoke=1')
    client = re.search(rb'\[loader\] started pid=(\d+) file=/win\.elf', data)
    require(client and re.search(rb'\[wait\] pid=' + client[1] + rb' kind=exited code=0\r?\n', data),
            'foreground shared-buffer lifecycle failed')
    report['foreground_pid'] = int(client[1])
    require(startup.recovered(guest, graphics, report.setdefault('after_foreground', [])),
            'foreground cleanup did not restore the empty compositor')
    startup.stop_services(guest, *services)
    require(startup.recovered(guest, report['base'], report.setdefault('exit', [])), 'service resources still in use')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'fixture', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--system-source', type=Path, default=ROOT, help='source tree bound by the system manifest')
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    system, source, fixture = (p.resolve(strict=True) for p in (args.system, args.system_source, args.fixture))
    inputs = verify_inputs(system, source, fixture)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cpus': args.cpus, 'inputs': inputs, 'cases': []}
    try:
        with TemporaryDirectory(dir=out) as tmp:
            disk = Path(tmp) / 'work.img'
            create_fat32(disk, 512)
            with Disk(disk, tmp) as fs:
                fs.command('import', '/win.elf', fixture / 'mobius_multiwindow.elf')
                fs.command('sync')
                require(sha_file(fs.export('/win.elf')) == inputs['probe_sha256'], 'installed probe differs')
            report['initial_disk_sha256'] = sha_file(disk)
            guest = startup.observed_guest(system / 'xos-install.iso', 'mu7', work_disk=disk,
                                           cpus=args.cpus, log_dir=out)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                exercise(guest, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha_file(out / 'mu7_serial.log')
        require(inputs == verify_inputs(system, source, fixture), 'inputs changed during guest run')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS native client window, process, IPC and display recovery', len(report['cases']))


if __name__ == '__main__':
    main()
