#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure resident Qt startup on fresh XOS disks and check delayed reclamation."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
from statistics import median
import subprocess
from tempfile import TemporaryDirectory
import time

from mobius_mu1_product_disk import PRODUCTS, verify_product_disk
from mobius_mu1_qt_guest import Guest, command, editor_key, launched_apps, logout, pump, send_bytes
from mobius_mu2_qt_guest import DEMO, NOTES, geometry, gesture, point, title
from mobius_guest_frames import capture
from release_launcher import storage_backend
from xypm_format import load_json, require, sha_file
from xypm_image import Disk


def check_storage(metadata, backend):
    storage = metadata['storage_backend']
    expected = {'ata': ('ata_primary_master', 0, 'dma_denied'),
                'virtio': ('virtio_blk_modern', 49, 'trusted_device_no_iommu')}
    require((storage['backend'], storage['pci_instance'], storage['dma_remapping']) == expected[backend],
            'work disk does not match system storage configuration')


class observed_guest(Guest):
    def expect_any(self, expected_values, *, start=0, timeout=12):
        # A panic is a terminal result, even if an ELF has a long load timeout.
        panic = b'[panic] result=halt'
        found = super().expect_any((*expected_values, panic), start=start, timeout=timeout)
        require(found != panic, 'guest panic, see mu7_serial.log')
        return found


def normalized(data):
    # SMP migration reports can split the supervisor's decimal fields.
    return re.sub(rb'\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n', b'', data)


def checked(guest, line, marker):
    data = normalized(command(guest, line, b'xsh> ', timeout=90))
    require(marker in data, f'{line} failed: {data[-400:]!r}')
    return data


def resources(guest):
    data = checked(guest, 'stats', b'[resources]')
    match = re.search(rb'\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)', data)
    require(match, 'bad resource observation')
    return list(map(int, match.groups()))


def fields(guest, command_name, marker, names):
    data = checked(guest, command_name, marker)
    row = {key.decode(): int(value) for key, value in re.findall(rb'(\w+)=(\d+)', data)}
    require(set(row) == set(names.split()), f'incomplete {command_name} response: {data!r}')
    return row


def sample(guest, with_graphics):
    snapshot = {'resources': resources(guest)}
    snapshot['ipc'] = fields(guest, 'ipc-info', b'[ipc-resources-detail]',
                             'at_ns endpoints notifications wait_sets grants mappings calls '
                             'queued delivered backing_pages mapped_pages')
    if with_graphics:
        snapshot['mobius'] = fields(guest, 'interactium-resources', b'[mobius-resources]',
                                    'sampled_at_ns grants attached sessions windows drawables pending_inputs')
    return snapshot


def occupancy(snapshot):
    return {key: {name: count for name, count in row.items() if name not in ('at_ns', 'sampled_at_ns')}
            for key, row in snapshot.items() if key != 'resources'}


def recovered(guest, target, observations):
    # Waiting for a child and dropping the last compositor mapping can be
    # observed on different ticks. Keep every sample, including the first one.
    began = time.monotonic()
    while True:
        elapsed = time.monotonic() - began
        current = sample(guest, 'mobius' in target)
        observations.append({'after_s': round(elapsed, 3), **current})
        if current['resources'] == target['resources'] and occupancy(current) == occupancy(target):
            return True
        if time.monotonic() - began >= 30:
            return False
        pump(guest, .2)


def start_services(guest):
    start = len(guest.output)
    data = checked(guest, 'display-start', b'result=0')
    display = int(re.search(rb'\[display-start\] pid=(\d+) result=0', data)[1])
    guest.expect(b'[display-service] ready', start=start, timeout=90)
    start = len(guest.output)
    data = checked(guest, 'interactium-start existing-display', b'[interactium-start]')
    compositor = int(re.search(rb'\[interactium-start\] pid=(\d+) display=0', data)[1])
    guest.expect(b'[interactium-service] ready', start=start, timeout=120)
    return display, compositor


def stop_services(guest, display, compositor):
    checked(guest, f'kill {compositor}', b'kill: accepted')
    checked(guest, f'wait {compositor}', f'[wait] pid={compositor} kind=killed'.encode())
    data = checked(guest, 'exec gfxdemo stop', b'image=gfxdemo')
    data = re.sub(rb'\[display-service\] stopped\r?\n', b'', data, count=1)
    data = re.sub(rb'\[task\] event=reclaimed pid=' + str(display).encode() + rb' pages=\d+\r?\n',
                  b'', data, count=1)
    helper = re.search(rb'\[loader\] started pid=(\d+) image=gfxdemo', data)[1]
    require(b'[wait] pid=' + helper + b' kind=exited code=0\n' in data.replace(b'\r\n', b'\n'),
            'display shutdown helper failed')
    checked(guest, f'wait {display}', f'[wait] pid={display} kind=exited code=0'.encode())


def desktop_visible(frame):
    # Check both the wallpaper and a later scanline containing the blue Files icon.
    if frame.size != (800, 600):
        return False
    r, g, b = frame.getpixel((337, 572))
    return r < 30 and 100 < g < 200 and b > 220 and frame.getpixel((250, 170)) != frame.getpixel((400, 350))


def exercise(guest, folder, record, controller, timeout, reopen, desktop_only=False):
    def mark(key):
        wall[key] = round(time.monotonic() - began, 3)
        print(key, wall[key], flush=True)

    def scan(name, matches):
        capture(guest.qmp, folder, name, matches, timeout=75)
        mark(name + '_scanout')
        record['frames'][name] = sha_file(folder / (name + '.png'))

    def launch(app, label):
        pump(guest, .6)
        start = len(guest.output)
        mark(label + '_selected')
        gesture(guest, dock[app])
        guest.expect(b'MU2_NOTICE Opening', start=start, timeout=90)
        mark(label + '_opening')
        guest.expect(('MU1_APP_STARTED id=' + app).encode(), start=start, timeout=timeout)
        mark(label + '_started')
        if app == DEMO:
            counter = geometry(guest, app, 'counter', 'ready', start, 180)
            quick = geometry(guest, app, 'quick_note', 'ready', start, 180)
            mark(label + '_ready')
            scan(label, lambda im: title(im, counter) and title(im, quick))
            return counter, quick
        editor = geometry(guest, app, 'editor', 'ready', start, 180)
        guest.expect(b'QT_EDITOR_READY', start=start, timeout=90)
        mark(label + '_ready')
        scan(label, lambda im: title(im, editor))
        editor_key(guest)
        mark(label + '_input')
        return editor

    guest.expect(b'xos64> ', timeout=90)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=90)
    checked(guest, 'demo quiet', b'demo tasks')
    checked(guest, 'audio stop', b'audio: service stopped')
    until = time.monotonic() + 15
    while resources(guest)[1:] != [2, 0]:
        require(time.monotonic() < until, 'demo shutdown did not settle')
        pump(guest, .1)
    record['baseline'] = sample(guest, False)
    services = start_services(guest)
    record['with_graphics'] = sample(guest, True)
    require(not any(occupancy(record['with_graphics'])['mobius'].values()), 'busy compositor at startup')
    wall = record['elapsed_wall_s'] = {}
    record['frames'] = {}
    begin = len(guest.output)
    began = time.monotonic()
    send_bytes(guest, ('interactium-session ' + controller + ' --mu1\r').encode())
    guest.expect(b'MU1_SESSION_STARTED', start=begin, timeout=timeout)
    mark('desktop_started')
    dock = {app: point(guest, f'MU2_DOCK id={app} xy=', begin, 180) for app in (NOTES, DEMO)}
    require(dock[NOTES] != dock[DEMO], 'Dock applications overlap')
    mark('desktop_ready')
    scan('desktop', desktop_visible)
    if not desktop_only:
        counter, quick = launch(DEMO, 'demo')
        editor = launch(NOTES, 'notes')
        if reopen:
            start = len(guest.output)
            gesture(guest, (editor['close_x'], editor['close_y']))
            guest.expect(b'MU2_EXIT id=xos.notes outcome=1', start=start, timeout=90)
            scan('survivor', lambda im: title(im, counter) and title(im, quick) and not title(im, editor))
            launch(NOTES, 'reopened')
    output = normalized(bytes(guest.output[begin:]))
    launches = record['launches'] = launched_apps(output)
    expected = [] if desktop_only else [DEMO, NOTES, NOTES] if reopen else [DEMO, NOTES]
    require([item['id'] for item in launches] == expected and
            len({item['pid'] for item in launches}) == len(expected), 'unexpected child identity')
    require(output.count(b'MU1_SESSION_STARTED') == output.count(b'[mobius] ready') == 1 and
            output.count(b'MU1_APP_ENDED') == int(reopen), 'unexpected app or desktop exit')
    require(b'XOS QPA: Interactium' not in output, 'QPA transport error')
    record['reported_frame_ns'] = [int(ns) for ns in re.findall(rb'\[qpa-frame\] rects=\d+ stride=\d+ ns=(\d+)', output)]
    start = len(guest.output)
    gesture(guest, (36, 534))
    pump(guest, .9)
    logout(guest, start, 0 if desktop_only else 2)
    mark('logout')
    session_ok = recovered(guest, record['with_graphics'], record.setdefault('after_logout', []))
    stop_services(guest, *services)
    service_ok = recovered(guest, record['baseline'], record.setdefault('after_services', []))
    require(session_ok and service_ok, 'resource recovery mismatch')
    spans = record['durations_wall_s'] = {'desktop': wall['desktop_scanout']}
    if desktop_only:
        return
    for label in ('demo', 'notes', 'reopened') if reopen else ('demo', 'notes'):
        spans[label] = round(wall[label + '_scanout'] - wall[label + '_selected'], 3)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('system', 'build', 'profile', 'packages', 'installed-disk', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    parser.add_argument('--work-disk-backend', choices=('ata', 'virtio'),
                        help='match the system build, virtio uses trusted QEMU device 06.0')
    parser.add_argument('--rounds', type=int, choices=range(1, 11), default=5)
    parser.add_argument('--load-timeout', type=int, default=900)
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument('--desktop-only', action='store_true', help='verify desktop scanout and logout without launching apps')
    scope.add_argument('--single-launch', action='store_true', help='omit the second Notes launch')
    parser.add_argument('--probe-controller', type=Path, help='use a separate diagnostic controller on the test copy')
    args = parser.parse_args()
    os.environ.setdefault('XOS_QMP_TRANSPORT', 'pipe')
    manifest = args.system / 'manifest.json'
    image = args.system / 'xos-install.iso'
    metadata = load_json(manifest)
    args.work_disk_backend = args.work_disk_backend or storage_backend(metadata['storage_backend'])
    require(args.work_disk_backend in ('ata', 'virtio'), 'unsupported desktop work disk')
    check_storage(metadata, args.work_disk_backend)
    require(sha_file(image) == metadata['artifacts'][image.name]['sha256'], 'wrong XOS ISO')
    packages = dict(zip(PRODUCTS, (args.packages / (name + '.xpk') for name in ('mobius', 'notes', 'qt_demo'))))
    elfs = {'/' + name: args.build / filename for members in PRODUCTS.values() for name, filename in members.items()}
    source = Path(__file__).resolve()
    inputs = [image, manifest, args.installed_disk, args.profile, *packages.values(), *elfs.values(),
              *(p.with_suffix('.receipt.json') for p in elfs.values()), source,
              *(source.parent / file for file in ('mobius_mu1_product_disk.py', 'mobius_mu1_qt_guest.py',
                                                 'mobius_mu2_qt_guest.py', 'mobius_guest_frames.py'))]
    controller = '/usr/bin/mobius-session.elf'
    if args.probe_controller:
        controller = '/probe.elf'
        inputs.append(args.probe_controller)
    frozen = {p: sha_file(p) for p in inputs}
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    samples = []
    report = {'status': 'failed', 'controller': controller, 'cpus': args.cpus, 'rounds': args.rounds,
              'work_disk_backend': args.work_disk_backend, 'storage': metadata['storage_backend'],
              'system_build_id': metadata['build_id'], 'system_manifest_sha256': frozen[manifest],
              'iso_sha256': frozen[image], 'profile_sha256': frozen[args.profile],
              'disk_sha256': frozen[args.installed_disk], 'runner_sha256': frozen[source], 'samples': samples}
    profile = load_json(args.profile)
    try:
        if args.probe_controller:
            report['probe_controller_sha256'] = frozen[args.probe_controller]
        for index in range(args.rounds):
            folder = out / f'boot_{index + 1}'
            folder.mkdir()
            record = {'status': 'failed'}
            samples.append(record)
            with TemporaryDirectory(dir=folder) as tmp:
                disk = Path(tmp) / 'work.img'
                shutil.copyfile(args.installed_disk, disk)
                if args.probe_controller:
                    with Disk(disk, tmp, False) as fs:
                        require(fs.info(controller) is None, 'probe path already occupied')
                        fs.command('import', controller, args.probe_controller)
                        fs.command('sync')
                        require(sha_file(fs.export(controller)) == frozen[args.probe_controller], 'probe copy mismatch')
                before = verify_product_disk(disk, profile, packages, elfs)
                require(before == report.setdefault('installed', before), 'product changed before boot')
                record['initial_disk_sha256'] = sha_file(disk)
                guest = observed_guest(image, 'mu7', cpus=args.cpus, work_disk=disk, log_dir=folder,
                                       work_disk_backend=args.work_disk_backend)
                try:
                    report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                    exercise(guest, folder, record, controller, args.load_timeout,
                             not (args.single_launch or args.desktop_only), args.desktop_only)
                finally:
                    guest.close()
                    record['serial_sha256'] = sha_file(folder / 'mu7_serial.log')
                require(verify_product_disk(disk, profile, packages, elfs) == before, 'product changed during boot')
            require(all(sha_file(p) == value for p, value in frozen.items()), 'qualification input changed')
            record['status'] = 'passed'
            (folder / 'sample.json').write_text(json.dumps(record, indent=2) + '\n')
        report['summary_wall_s'] = {}
        for key in samples[0]['durations_wall_s']:
            values = [row['durations_wall_s'][key] for row in samples]
            report['summary_wall_s'][key] = {'median': median(values), 'max': max(values)}
        report['status'] = 'passed'
        print('PASS desktop scanout and exact session and service reclamation' if args.desktop_only else
              'PASS fresh launches, scanouts, Notes input and exact session and service reclamation', args.rounds)
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
