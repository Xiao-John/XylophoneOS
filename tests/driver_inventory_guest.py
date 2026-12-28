#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""PC boot inventory, real device matching, automatic Xsh launch and sys112 admission."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from boot_smoke import Guest
from driver_manager_guest import check, status, sample
from make_work_disk import create_fat32
from process_smoke import command
from run_qemu import qemu_command
from shell_launch_support import bind_system, check_hash, sha
from task_smoke import pump, send_bytes
from toolchain import tool
from work_disk import transfer


def build_probe(system, out):
    sdk = system / 'sdk'
    source = root / 'tests/fixtures/ipc_device/driver_inventory_guest.cpp'
    binary = out / 'inventory.elf'
    for folder, name in (('shared', 'device_abi.hpp'), ('user', 'device.hpp')):
        check_hash(sdk / 'include/xos' / name, sha(root / 'src' / folder / 'include/xos' / name), 'SDK header')
    subprocess.run([tool('g++'), '-std=c++20', '-Os', '-Wall', '-Wextra', '-Werror',
                    '-ffreestanding', '-fno-exceptions', '-fno-rtti', '-fno-stack-protector', '-fno-pic',
                    '-fno-pie', '-mno-red-zone', '-mgeneral-regs-only', '-nostdinc++', '-I', str(sdk / 'include'),
                    str(source), '-nostdlib', '-static', '-no-pie',
                    '-Wl,--gc-sections,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                    '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), '-Wl,--start-group',
                    str(sdk / 'lib/libxos.a'), str(sdk / 'lib/libxos_loader.a'), '-Wl,--end-group',
                    '-o', str(binary)], check=True)
    return binary


def inventory(guest, nics, audio, other, storage):
    data = command(guest, 'driver scan', b'[driver-scan]')
    rows = re.findall(rb'\[pci\] instance=(\d+) id=([0-9a-f]{4}:[0-9a-f]{4}) class=([0-9a-f]{6}) '
                      rb'match=(\w+) bdf=([0-9a-f:.]+) revision=([0-9a-f]{2})', data)
    summary = re.search(rb'\[driver-scan\] count=(\d+) net=(\d+) pcm=(\d+)', data)
    check(rows and summary and tuple(map(int, summary.groups())) == (len(rows), len(nics), int(bool(audio))), data)
    order = [int(row[0]) for row in rows]
    check(order == sorted(set(order)), rows)
    for instance, identity, code, match, bdf, _ in rows:
        n = int(instance) - 1
        check(bdf == f'{n >> 8:02x}:{n >> 3 & 31:02x}.{n & 7}'.encode(), rows)
        if match == b'net':
            check(identity == b'1af4:1041' and code == b'020000', rows)
        elif match == b'pcm':
            check(identity == b'1af4:1059' and code == b'040100', rows)
        elif match == b'bootstrap':
            check(identity == b'1af4:1042' and int(instance) == storage, rows)
        else:
            check(match == b'none', rows)
    check([int(r[0]) for r in rows if r[3] == b'bootstrap'] == ([storage] if storage else []), rows)
    check([int(r[0]) for r in rows if r[3] == b'net'] == nics, rows)
    check([int(r[0]) for r in rows if r[3] == b'pcm'] == ([audio] if audio else []), rows)
    if other:
        check(any(r[1] == b'8086:100e' and r[3] == b'none' for r in rows), rows)
    return rows


def run_case(guest, case, policy, nics, audio, other, pinned, denied, storage):
    guest.expect(b'xos64> ', timeout=45)
    start = len(guest.output)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, start=start, timeout=45)
    boot = bytes(guest.output[start:])
    if case['name'] == 'recovery':
        check(b'maintenance: persistent recovery required' in boot, boot)
        command(guest, 'driver auto', b'command blocked')
        command(guest, 'ps', b'name=supervisor ')
        for marker in (b'[driver-auto]', b'name=net_service ', b'name=pcm_service ', b'[pcm] ready', b'[net] ready'):
            check(marker not in guest.output, marker)
        case.update(status='passed', autostart_blocked=True)
        return
    command(guest, 'demo quiet', b'demo tasks')
    pump(guest, .3)
    listing = command(guest, 'driver list', b'[driver-config]')
    check(f'autostart={policy}'.encode() in listing, listing)
    check((b' stack_instance=41 ' in listing) == pinned, listing)
    auto = policy != 'off'
    check((b'presence=boot_snapshot' if auto else b'presence=unknown') in listing, listing)
    raw = policy.startswith('raw')
    selected = 41 if pinned and 41 in nics else nics[0] if not pinned and len(nics) == 1 else 0
    devices = (('net', 'raw' if raw else 'stack', selected, len(nics)),
               ('pcm', 'output', audio, int(bool(audio))))
    shared_irq = case['name'] == 'shared_irq'
    listed = {}
    for name, mode, instance, count in devices:
        if name == 'net' and shared_irq:
            check(b'[driver-auto] net action=failed instance=41 mode=raw' in boot, boot)
            listed[name] = status(listing, name, mode, instance, 'failed', -5)
            continue
        wanted = 'absent' if not count else 'started' if instance else 'pin_missing' if pinned else 'ambiguous'
        if auto:
            check(f'[driver-auto] {name} action={wanted} instance={instance} '.encode() in boot, boot)
        else:
            check(b'[driver-auto]' not in boot, boot)
        launched = bool(instance and auto)
        listed[name] = status(listing, name, mode if launched or name == 'pcm' else 'stack',
                              instance if launched else 0, 'ready' if launched else 'idle')
    before = sample(guest)
    rows = inventory(guest, nics, audio, other, storage)
    check(rows == inventory(guest, nics, audio, other, storage), 'inconsistent inventory')
    cached = command(guest, 'driver list', b'[driver-config]')
    check(f'presence=boot_snapshot pci_count={len(rows)} net_candidates={len(nics)} '
          f'pcm_candidates={int(bool(audio))}'.encode() in cached, cached)
    check(before == sample(guest), 'scan changed resources')
    actions = command(guest, 'driver auto', b'[driver-auto]')
    for name, mode, instance, count in devices:
        if name == 'net' and shared_irq:
            wanted = 'failed'
            retry = status(actions, name, mode, instance, 'failed', -5)
            check(retry[0] > listed[name][0], 'explicit retry must be a fresh attempt')
        elif not count:
            wanted = 'absent'
        elif not instance:
            wanted = 'pin_missing' if pinned else 'ambiguous'
        else:
            wanted = 'active' if auto else 'dma_denied' if denied else 'started'
        check(f'[driver-auto] {name} action={wanted} instance={instance} mode={mode}'.encode() in actions, actions)
        if wanted == 'started':
            listed[name] = status(actions, name, mode, instance, 'ready')
    if auto or denied:
        check(before == sample(guest), 'automatic selection duplicated resources')
    if case['name'] == 'both':
        data = command(guest, 'exec-file /inventory.elf', b'PCI_INVENTORY_ABI_', timeout=25)
        check(b'PCI_INVENTORY_ABI_PASS' in data and b'kind=exited code=0' in data, data)
        case['ordinary_abi'] = 'passed'
        if not denied:
            conflict = command(guest, 'driver auto net' + ('' if raw else ' raw'), b'[driver-auto]')
            check(f'net action=mode_conflict instance={selected} '.encode() in conflict, conflict)
            if not raw:
                command(guest, 'net-info', b'[net-info] sessions=')
            command(guest, 'pcm-play 160', b'PCM_PROBE_PASS frames=7680', timeout=30)
    if len(nics) == 2 and not pinned:
        data = command(guest, 'driver start net 41', b'[driver]')
        status(data, 'net', 'stack', 41, 'ready')
        status(command(guest, 'driver stop net', b'[driver]'), 'net', 'stack', 41, 'exited')
    if pinned and nics and not selected:
        command(guest, 'driver start net 57', b'[driver] blocked=static_instance')
    for name, mode, instance, _ in devices:
        if not listed[name][1]:
            continue
        current = status(command(guest, 'driver show ' + name, b'[driver]'), name, mode, instance, 'ready')
        check(current == listed[name], 'PID or attempt changed')
        status(command(guest, 'driver stop ' + name, b'[driver]'), name, mode, instance, 'exited')
        suffix = ' raw' if mode == 'raw' else ''
        restarted = command(guest, 'driver auto ' + name + suffix, b'[driver-auto]')
        check(f'[driver-auto] {name} action=started instance={instance}'.encode() in restarted, restarted)
        attempt, pid = status(restarted, name, mode, instance, 'ready')
        check(attempt > current[0] and pid != current[1], 'old activation reused')
        status(command(guest, 'driver stop ' + name, b'[driver]'), name, mode, instance, 'exited')
        if mode == 'raw':
            command(guest, 'driver auto net', f'net action=stack_unavailable instance={instance} '.encode())
    if storage:
        blocked = command(guest, f'driver start pcm {storage}', b'[driver]')
        status(blocked, 'pcm', 'output', storage, 'failed')
        check(b'stage=bootstrap_reserved result=-3' in blocked, blocked)
        command(guest, 'sync', b'[files] sync=ok')
    check(rows == inventory(guest, nics, audio, other, storage), 'device state changed boot snapshot')
    case.update(status='passed', functions=len(rows), nics=nics, pcm=audio, other=other, before_scan=before)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument('--default', action='store_true', help='stock DMA-denied system')
    profiles.add_argument('--manual', action='store_true', help='trusted lwIP, no automatic launch at boot')
    profiles.add_argument('--raw', action='store_true', help='trusted raw,pcm autostart, no lwIP')
    profiles.add_argument('--pinned', action='store_true', help='net,pcm with an installation fixed to instance 41')
    args = parser.parse_args()
    system, out = args.system.resolve(strict=True), args.output.resolve()
    out.relative_to(root / 'build')
    manifest = bind_system(system)
    abi = json.loads((system / 'sdk/manifest.json').read_bytes())['device_authorization']
    check(abi['syscall'] == 112 and abi['operations'][15] == 'pci_boot_entry' and
          abi['pci_boot_entry']['operation'] == 16 and abi['pci_boot_entry']['output_bytes'] == 32,
          'missing SDK inventory operation')
    policy = 'off' if args.default or args.manual else 'raw,pcm' if args.raw else 'net,pcm'
    check(manifest['driver_autostart'] == policy, 'wrong autostart policy')
    dma = 'dma_denied' if args.default else 'trusted_device_no_iommu'
    check(manifest['storage_backend']['dma_remapping'] == dma, 'wrong DMA policy')
    backend = manifest['storage_backend']
    storage = backend['pci_instance']
    check((backend['backend'], storage) in (('ata_primary_master', 0), ('virtio_blk_modern', 49)),
          'unsupported work disk for this test')
    image = system / 'xos-install.iso'
    out.mkdir(parents=True, exist_ok=False)
    probe = build_probe(system, out)
    report = dict(status='failed', build_id=manifest['build_id'], iso=sha(image), policy=policy,
                  manifest=sha(system / 'manifest.json'), test=sha(Path(__file__)), probe=sha(probe), cases=[])
    # i440fx routes slots 5 and 6 to IRQ 10. Give the NIC its own IRQ
    # by swapping it with polling PCM, then also exercise the shared line.
    tests = [('both', [41], 57, False)]
    if storage:
        check(args.raw, 'use the raw,pcm profile for the sealed disk matrix')
        tests = [('both', [57], 41, False), ('shared_irq', [41], 57, False)]
    elif args.pinned:
        tests += [('pinned_pair', [41, 57], 0, False), ('pin_missing', [57], 0, False)]
    elif policy == 'net,pcm':
        tests += [('empty', [], 0, False), ('nic', [41], 0, False), ('sound', [], 57, False),
                  ('two_nics', [41, 57], 0, False), ('moved_nic', [57], 0, False),
                  ('unmatched', [], 0, True), ('recovery', [41], 57, False)]
    try:
        for name, nics, audio, other in tests:
            with tempfile.TemporaryDirectory(prefix='xos_inventory_') as folder:
                disk = Path(folder) / 'work.img'
                create_fat32(disk, 512)
                if name == 'both':
                    transfer(disk, 'import', '/inventory.elf', probe)
                if name == 'recovery':
                    for path in ('/var', '/var/lib', '/var/lib/xypm'):
                        transfer(disk, 'mkdir', path)
                    marker = Path(folder) / 'pending'
                    marker.write_bytes(b'pending recovery')
                    transfer(disk, 'import', '/var/lib/xypm/transaction', marker)
                cmd = qemu_command(image, iso=True, work_disk=disk, network=bool(nics) if storage else 41 in nics,
                                   pcm_capture=out / (name + '.wav') if audio else None)
                if name == 'shared_irq':
                    # Deliberately undo the normal QEMU placement for this negative case.
                    cmd = [part.replace('addr=07.0', 'addr=05.0') if part.startswith('virtio-net-pci,')
                           else part.replace('addr=05.0', 'addr=07.0') if part.startswith('virtio-sound-pci,')
                           else part for part in cmd]
                if not storage and 57 in nics:
                    cmd += ['-netdev', 'user,id=second', '-device',
                            'virtio-net-pci,netdev=second,disable-legacy=on,romfile=,addr=07.0']
                if other:
                    cmd += ['-netdev', 'user,id=other', '-device', 'e1000,netdev=other,romfile=,addr=05.0']
                case = {'name': name, 'command': cmd, 'status': 'failed'}
                report['cases'].append(case)
                guest = Guest(image, name, qmp_enabled=False, log_dir=out, serial_command=cmd)
                try:
                    run_case(guest, case, policy, nics, audio, other, args.pinned, args.default, storage)
                finally:
                    guest.close()
                print('DRIVER_INVENTORY_PASS', name, flush=True)
        report['status'] = 'passed'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
