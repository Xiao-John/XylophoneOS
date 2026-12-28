#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the Xsh driver manager against real PC Virtio network and sound devices."""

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
from release_launcher import storage_backend
from run_qemu import pc_driver_instances
from f20_ipc_resource_guest import snapshot
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import check_hash, relative_file, sha
from task_smoke import pump, send_bytes


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def status(output, name, mode, instance, phase, grant_error=None):
    prefix = f'[driver] {name} mode={mode} instance={instance} phase={phase}'.encode()
    lines = [line for line in output.splitlines() if prefix + b' ' in line]
    check(len(lines) == 1, f'expected one {prefix!r} in {output!r}')
    values = dict(re.findall(rb'(\w+)=([^\s]+)', lines[0]))
    attempt, pid = int(values[b'attempt']), int(values[b'pid'])
    check((phase == 'idle') == (attempt == 0), lines[0])
    check((phase == 'ready') == (pid > 0), lines[0])
    if grant_error is not None:
        stages = (b'policy', b'grant') if grant_error == -3 else (b'grant',)
        check(values[b'stage'] in stages and int(values[b'result']) == grant_error, lines[0])
    if phase == 'failed':
        check(int(values.get(b'result', b'0')) < 0 or int(values.get(b'exit_code', b'0')) != 0,
              f'missing failure cause: {lines[0]!r}')
    return attempt, pid


def sample(guest):
    ipc = snapshot(guest)
    return {'free_tasks_completions': resources(guest), 'ipc_pools': ipc['pools'],
            'ipc_details': ipc['details']}


def run(guest, report, args):
    nic, sound = pc_driver_instances(report['work_disk_backend'])
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    pump(guest, .3)
    checks = report['checks']

    def driver(line, marker=b'[driver]'):
        return command(guest, 'driver ' + line, marker, timeout=30)

    def show(name, mode, instance, phase='ready'):
        return status(driver('show ' + name), name, mode, instance, phase)

    def start_net(mode='raw', instance=nic, grant_error=None):
        suffix = ' raw' if mode == 'raw' else ''
        phase = 'ready' if grant_error is None else 'failed'
        return status(driver(f'start net {instance}{suffix}'), 'net', mode, instance, phase, grant_error)

    def start_pcm(grant_error=None):
        phase = 'ready' if grant_error is None else 'failed'
        return status(driver(f'start pcm {sound}'), 'pcm', 'output', sound, phase, grant_error)

    def stop(name, mode, instance, attempt):
        ended = status(driver('stop ' + name), name, mode, instance, 'exited')
        check(ended == (attempt, 0), f'wrong attempt stopped: {ended}')

    command(guest, 'type driver', b'driver: Xsh builtin')
    command(guest, 'net-stop', b'net: no owned service')
    command(guest, 'pcm-stop', b'pcm: no owned service')
    listing = driver('list')
    status(listing, 'net', 'stack', 0, 'idle')
    status(listing, 'pcm', 'output', 0, 'idle')
    for invalid in ('0', '65537', '41x', '18446744073709551657'):
        driver(f'start net {invalid} raw', b'[driver] blocked=invalid_instance')
    show('net', 'stack', 0, 'idle')
    checks.append('list_and_invalid_instance_without_activation')

    if b'net=stack,raw' not in listing:
        missing = driver(f'start net {nic}')
        status(missing, 'net', 'stack', nic, 'failed')
        check(b'stage=stack_unavailable' in missing, missing)
        checks.append('missing_stack_requires_explicit_raw')
    if args.deny_dma:
        start_net(grant_error=-3)
        start_pcm(grant_error=-3)
        show('net', 'raw', nic, 'failed')
        show('pcm', 'output', sound, 'failed')
        checks.append('default_dma_policy_denies_both_drivers')
        return

    start_net(instance=249, grant_error=-7)  # PCI 00:1f.0 is empty in this profile.
    show('net', 'raw', 249, 'failed')
    checks.append('absent_device_failure')
    for name, mode, instance, suffix in (('net', 'raw', sound, ' raw'), ('pcm', 'output', nic, '')):
        mismatch = driver(f'start {name} {instance}{suffix}')
        status(mismatch, name, mode, instance, 'failed')
        check(b'phase=ready' not in mismatch, mismatch)
    checks.append('wrong_device_type_never_ready')
    data = command(guest, f'net-probe {nic}', b'kind=exited code=0', timeout=30)
    check(b'NET_USER_DRIVER_PASS' in data and b'[net] close=0' in data, data)
    checks.append('one_shot_arp_irq_and_reset')

    # Legacy launches return their PID before the service publishes its endpoint.
    for name, line, ready, mode, instance in (
            ('net', f'net-start {nic} raw', b'[net] ready user_driver=1', 'raw', nic),
            ('pcm', f'pcm-start {sound}', b'[pcm] ready rate=48000', 'output', sound)):
        offset = len(guest.output)
        prefix = f'[{name}-start] pid='.encode()
        receipt = command(guest, line, prefix)
        guest.expect(ready, start=offset, timeout=30)
        pid = re.search(re.escape(prefix) + rb'(\d+)', receipt)
        attempt, owned = show(name, mode, instance)
        check(pid and int(pid[1]) == owned, f'legacy launch differs from manager: {receipt!r}')
        stop(name, mode, instance, attempt)
        command(guest, f'wait {owned}', b'wait: error=-1')
    checks.append('legacy_launch_manager_stop_and_single_reap')

    net = start_net()
    driver(f'start net {nic} raw', b'[driver] blocked=')
    driver(f'start pcm {nic}', b'[driver] blocked=')
    check(show('net', 'raw', nic) == net, 'duplicate start replaced network owner')
    pcm = start_pcm()
    check(pcm[0] > net[0] and pcm[1] != net[1], 'driver identities overlap')
    command(guest, 'pcm-play 160', b'PCM_PROBE_PASS frames=7680', timeout=30)
    command(guest, 'pcm-stop', b'[pcm-stop] exited')
    check(show('pcm', 'output', sound, 'exited') == (pcm[0], 0), 'PCM exit not collected')
    check(show('net', 'raw', nic) == net, 'PCM stop broke network')
    command(guest, 'net-stop', f'[wait] pid={net[1]} kind=exited code=0'.encode())
    check(show('net', 'raw', nic, 'exited') == (net[0], 0), 'network exit not collected')
    checks.append('manager_launch_legacy_stop_conflicts_coexistence_and_playback')

    if args.stack:
        stack = start_net('stack')
        command(guest, 'net-info', b'[net-info] sessions=')
        check(show('net', 'stack', nic) == stack, 'stack identity changed')
        stop('net', 'stack', nic, stack[0])
        checks.append('net2_resources_and_stop')

    report['baseline'] = sample(guest)
    previous = max(net[0], pcm[0])
    for cycle in range(args.rounds):
        net, pcm = start_net(), start_pcm()
        check(previous < net[0] < pcm[0], f'non-increasing attempt in round {cycle + 1}')
        previous = pcm[0]
        stop('net', 'raw', nic, net[0])
        check(show('pcm', 'output', sound) == pcm, 'network stop broke PCM')
        stop('pcm', 'output', sound, pcm[0])
        current = sample(guest)
        report['samples'].append(current)
        check(current == report['baseline'], f'resource drift after round {cycle + 1}: {current}')
    checks.append('repeated_both_drivers_reclaim_process_pages_and_ipc')

    # Abrupt exit may quarantine DMA. Do this last, without assuming another GRANT.
    net, pcm = start_net(), start_pcm()
    command(guest, f'kill {net[1]}', b'kill: accepted')
    command(guest, f'wait {net[1]}', f'[wait] pid={net[1]} kind=killed'.encode())
    check(show('net', 'raw', nic, 'failed') == (net[0], 0), 'explicit wait lost exit')
    command(guest, f'wait {net[1]}', b'wait: error=-1')
    command(guest, f'kill {pcm[1]}', b'kill: accepted')
    pump(guest, .2)
    check(show('pcm', 'output', sound, 'failed') == (pcm[0], 0), 'show did not reap PCM')
    command(guest, f'wait {pcm[1]}', b'wait: error=-1')
    checks.append('abrupt_exit_explicit_wait_and_show_each_reap_once')
    # The killed NIC has unconfirmed DMA. Verify a real kernel refusal on a new attempt.
    rejected = start_net(grant_error=-11)
    check(rejected[0] > pcm[0], 'failed regrant reused old attempt')
    checks.append('unconfirmed_reset_rejects_nic_regrant')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument('--stack', action='store_true', help='also exercise an lwIP-enabled system')
    profile.add_argument('--deny-dma', action='store_true', help='exercise a stock DMA-denied system')
    parser.add_argument('--rounds', type=int, default=2, metavar='N')
    args = parser.parse_args()
    if not 1 <= args.rounds <= 100:
        parser.error('--rounds must be between 1 and 100')
    system, out = args.system.resolve(strict=True), args.output.resolve()
    if out == root or root in out.parents and root / 'build' not in out.parents:
        parser.error('output must be external or inside build/')
    manifest = json.loads((system / 'manifest.json').read_bytes())
    policy = 'dma_denied' if args.deny_dma else 'trusted_device_no_iommu'
    check(manifest['storage_backend']['dma_remapping'] == policy, f'expected profile {policy}')
    # Bind the image and compiled sources independently of subsequent harness edits.
    for path, digest in manifest['sources'].items():
        if path.startswith(('src/', 'config/', 'scripts/')):
            check_hash(relative_file(root, path), digest, 'system input')
    image = system / 'xos-install.iso'
    check_hash(image, manifest['artifacts'][image.name]['sha256'], 'system ISO')
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'not_run', 'work_disk_backend': storage_backend(manifest['storage_backend']),
              'build_id': manifest['build_id'], 'profile': policy,
              'iso_sha256': sha(image), 'runner_sha256': sha(Path(__file__)), 'checks': [],
              'stack': args.stack, 'rounds': 0 if args.deny_dma else args.rounds, 'samples': []}
    with tempfile.TemporaryDirectory(prefix='xos_driver_manager_') as temp:
        disk = Path(temp) / 'work.img'
        guest = None
        try:
            create_fat32(disk, 512)
            guest = Guest(image, 'driver_manager', work_disk=disk, log_dir=out, network=True,
                          qmp_enabled=False, pcm_capture=out / 'output.wav')
            report['status'] = 'failed'
            report['qemu_command'] = guest.command
            report['qemu_version'] = subprocess.check_output([guest.command[0], '--version'],
                                                              text=True).splitlines()[0]
            run(guest, report, args)
            report['status'] = 'passed'
        except BaseException as error:
            report['error'] = str(error)
            raise
        finally:
            if guest is not None:
                guest.close()
            (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('DRIVER_MANAGER_GUEST_PASS', *report['checks'])


if __name__ == '__main__':
    main()
