#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Replace only Notes on a private MU1 disk, then cold boot before and after rollback."""
import argparse
import json
import sys
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
import time

from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import desktop_button, editor_key, editor_ready, enter_desktop, logout
from boot_smoke import Guest
from desktop_product_packages import press
from graphics_guest import start_graphics, stop_graphics
from process_smoke import command, resources
from task_smoke import send_bytes
from xypm_format import PackageError, load_json, require, sha_file
from xypm_image import transact


def exercise(image, disk, folder, result, *, mismatched):
    folder.mkdir()
    result.update(status='failed', disk_sha256=sha_file(disk), frames={}, controls={})
    guest = Guest(image, 'session', work_disk=disk, log_dir=folder)
    try:
        result['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
        guest.expect(b'xos64> ', timeout=60)
        send_bytes(guest, b'run\r')
        guest.expect_supervisor(trace=True, timeout=60)
        command(guest, 'demo quiet', b'demo tasks')
        command(guest, 'audio stop', b'xsh> ')
        result['baseline'] = resources(guest)
        services = start_graphics(guest)
        result['with_graphics'] = resources(guest)
        start, began = len(guest.output), time.monotonic()
        send_bytes(guest, b'interactium-session /usr/bin/mobius-session.elf --mu1\r')
        apps = enter_desktop(guest, start, began, folder, result, True)
        launch = len(guest.output)
        desktop_button(guest, 'Aurora Notes', apps, result['controls'], 'notes')
        guest.expect(b'DESKTOP_NOTICE Opening Notes', start=launch, timeout=60)
        if mismatched:
            guest.expect(b'MU1_LAUNCH_FAILED id=xos.notes error=-1', start=launch, timeout=360)
            guest.expect(b'DESKTOP_NOTICE Notes: Permission denied', start=launch, timeout=60)
        else:
            editor_ready(guest, launch)
            editor_key(guest)
            press(guest, 'esc')
            guest.expect(b'DESKTOP_NOTICE Notes exited (code 0)', start=launch, timeout=60)
        guest.expect(b'text=Running apps: None', start=launch, timeout=60)
        logout(guest, launch, 0)
        output = bytes(guest.output[start:])
        launched = re.findall(rb'MU1_APP_STARTED id=(\S+) pid=(\d+) generation=(\d+)', output)
        failures = re.findall(rb'MU1_LAUNCH_FAILED id=(\S+) error=(-?\d+)', output)
        require(output.count(b'DESKTOP_READY') == 1, 'desktop restarted')
        if mismatched:
            require(failures == [(b'xos.notes', b'-1')] and not launched and b'QT_EDITOR_READY' not in output,
                    'unexpected process launch or failure')
        else:
            require(not failures and len(launched) == 1 and launched[0][0] == b'xos.notes'
                    and b'MU1_APP_ENDED pid=' + launched[0][1] + b' outcome=1 code=0' in output,
                    'restored editor did not exit cleanly')
        result.update(launched=len(launched), denied=len(failures), after_logout=resources(guest))
        require(result['after_logout'] == result['with_graphics'], 'session did not reclaim resources')
        counters = command(guest, 'interactium-resources', b'[mobius-resources]')
        for name in ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs'):
            require(re.search(rb'\b' + name.encode() + rb'=0/\d+', counters), 'outstanding ' + name)
        stop_graphics(guest, *services)
        result['after_services'] = resources(guest)
        require(result['after_services'] == result['baseline'], 'graphics resources did not recover')
        result['status'] = 'passed'
    finally:
        guest.close()
        result['serial_sha256'] = sha_file(folder / 'session_serial.log')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'profile', 'installed-disk', 'mobius', 'notes', 'demo', 'build',
                 'alternate-notes', 'alternate-elf', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    image = args.system / 'xos-install.iso'
    manifest = args.system / 'manifest.json'
    metadata = json.loads(manifest.read_bytes())
    require(sha_file(image) == metadata['artifacts'][image.name]['sha256'], 'wrong XOS ISO')
    profile = load_json(args.profile)
    packages = dict(zip(PRODUCTS, (args.mobius, args.notes, args.demo)))
    elfs = {'/' + name: args.build / filename for members in PRODUCTS.values()
            for name, filename in members.items()}
    alt = '/usr/bin/notes.elf'
    require(sha_file(args.alternate_elf) != sha_file(elfs[alt]), 'supply a different Notes binary')
    args.output.mkdir(parents=True, exist_ok=False)
    helpers = {name: Path(sys.modules[name].__file__) for name in
               ('mobius_mu1_product_disk', 'mobius_mu1_qt_guest', 'xypm_image', 'xypm_format')}
    inputs = [image, manifest, args.profile, args.installed_disk, *packages.values(), *elfs.values(),
              args.alternate_notes, args.alternate_elf, Path(__file__), *helpers.values()]
    inputs += [p.with_suffix('.receipt.json') for p in (*elfs.values(), args.alternate_elf)]
    frozen = {p: sha_file(p) for p in inputs}
    report = {'status': 'failed', 'system_build_id': metadata['build_id'],
              'iso_sha256': frozen[image], 'system_manifest_sha256': frozen[manifest],
              'source_disk_sha256': frozen[args.installed_disk], 'profile_sha256': frozen[args.profile],
              'alternate_notes_sha256': frozen[args.alternate_notes], 'alternate_elf_sha256': frozen[args.alternate_elf],
              'runner_sha256': frozen[Path(__file__)],
              'helpers_sha256': {name: frozen[p] for name, p in helpers.items()}}
    try:
        report['installed'] = verify_product_disk(args.installed_disk, profile, packages, elfs)
        with TemporaryDirectory(prefix='candidates_', dir=args.output) as tmp:
            mixed, restored = (Path(tmp) / name for name in ('mixed.img', 'restored.img'))
            transact(args.installed_disk, mixed, profile, 'upgrade', package=args.alternate_notes,
                     expected_sha256=frozen[args.alternate_notes], require_initialized=True)
            try:
                verify_product_disk(mixed, profile, packages | {'xos.notes': args.alternate_notes},
                                    elfs | {alt: args.alternate_elf})
            except PackageError as error:
                require(str(error) == 'Installed image differs from pin: notes', str(error))
            else:
                raise AssertionError('mixed product accepted')
            report['mixed'] = {}
            exercise(image, mixed, args.output / 'mixed', report['mixed'], mismatched=True)
            print('PASS mismatched installed Notes denied and MU1 recovered', flush=True)
            transact(mixed, restored, profile, 'upgrade', package=args.notes,
                     expected_sha256=frozen[args.notes], require_initialized=True)
            require(verify_product_disk(restored, profile, packages, elfs) == report['installed'],
                    'restored disk differs from original product')
            report['restored'] = {}
            exercise(image, restored, args.output / 'restored', report['restored'], mismatched=False)
            require(verify_product_disk(restored, profile, packages, elfs) == report['installed'],
                    'guest altered restored package contents')
        require(all(sha_file(p) == digest for p, digest in frozen.items()), 'acceptance input changed')
        report['status'] = 'passed'
        print('PASS restored Notes launched, accepted input and exited cleanly')
    finally:
        (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
