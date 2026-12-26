#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Qualify four-kind IPC delegation at default and extended recipient quotas."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from f20_ipc_resource_guest import snapshot as ipc_snapshot
from build_ipc_exec_probe import INPUTS
from build_ipc_deadline_probe import INPUTS as DEADLINE_INPUTS
from build_ipc_profile_delegation_probe import INPUTS as DELEGATION_INPUTS
from make_work_disk import create_fat32
from process_smoke import command, resources
from task_smoke import send_bytes, pump
from work_disk import transfer
from xos_app import tree_receipt
from process_wait_any_guest import system_identity, verify_system_identity


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--fixture', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--repeat', type=int, default=3, choices=range(1, 17))
    parser.add_argument('--serial-only', action='store_true')
    parser.add_argument('--suite', choices=('delegation',), default='delegation')
    args = parser.parse_args()
    system, fixture, out = args.system.resolve(), args.fixture.resolve(), args.output.absolute()
    out.relative_to(ROOT / 'build')
    out.mkdir(parents=True, exist_ok=False)
    inputs = {'lifecycle': INPUTS, 'deadline': DEADLINE_INPUTS, 'delegation': DELEGATION_INPUTS,
              'handle_profile': DELEGATION_INPUTS}[args.suite]
    report = {'status': 'not_run', 'suite': args.suite, 'runner_sha256': sha(Path(__file__)), 'ipc_snapshot_helper_sha256': sha(ROOT / 'tests/f20_ipc_resource_guest.py'), 'checks': [],
              'not_run': ['sys81_explicit_channel_inheritance_stress', 'terminal_display_interactium_regression']}
    if args.suite == 'delegation':
        report['scope'] = 'native sys88 sender 8/16 by recipient 8/16 by four object kinds; quota failure retains consent, retry, receipt and local release; default lifecycle regression'
        report['not_run'] += ['WebKit revision2 rebuilt guest', 'Net2 combined guest',
                              'real copyout allocation failure injection', 'pthread cancellation', 'direct private handle-table count; IPC snapshots expose object pools and mappings']
    guest = None

    def verify_inputs():
        verify_system_identity(system, identity)
        if sha(fixture / 'receipt.json') != receipt_hash:
            raise ValueError('fixture receipt changed during acceptance')
        for name, digest in manifest['sources'].items():
            if sha(ROOT / name) != digest:
                raise ValueError('system source mismatch: ' + name)
        for name, info in manifest['artifacts'].items():
            if sha(system / name) != info['sha256']:
                raise ValueError('system artifact mismatch: ' + name)
        if receipt['sources'] != {name: sha(ROOT / name) for name in inputs}:
            raise ValueError('fixture source mismatch')
        if tree_receipt(system / 'sdk')[0] != receipt['sdk_tree_sha256']:
            raise ValueError('fixture SDK mismatch')
        for name, digest in receipt['artifacts'].items():
            if sha(fixture / name) != digest:
                raise ValueError('fixture artifact mismatch: ' + name)

    try:
        identity = system_identity(system)
        manifest = json.loads((system / 'manifest.json').read_text())
        receipt_bytes = (fixture / 'receipt.json').read_bytes()
        receipt_hash = hashlib.sha256(receipt_bytes).hexdigest()
        receipt = json.loads(receipt_bytes)
        verify_inputs()
        report.update(build_id=manifest['build_id'], image_sha256=sha(system / 'xos-install.iso'),
                      system_manifest_sha256=sha(system / 'manifest.json'),
                      fixture_receipt_sha256=sha(fixture / 'receipt.json'),
                      sdk_tree_sha256=receipt['sdk_tree_sha256'], artifacts=receipt['artifacts'])
        with tempfile.TemporaryDirectory(prefix='xos_ipc_exec_') as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            binary_name = {'lifecycle': 'ipc_exec_probe.elf', 'deadline': 'ipc_deadline_probe.elf',
                           'delegation': 'ipc_delegation_probe.elf',
                           'handle_profile': 'ipc_delegation_probe.elf'}[args.suite]
            transfer(disk, 'import', '/bin/ipcexec.elf', fixture / binary_name)
            report['initial_disk_sha256'] = sha(disk)
            guest = Guest(system / 'xos-install.iso', str(out.relative_to(ROOT / 'build')) + '/guest',
                          iso=True, work_disk=disk, qmp_enabled=not args.serial_only)
            report['qemu_command'] = guest.command
            guest.expect(b'xos64> ', timeout=60)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=60)
            command(guest, 'demo quiet', b'demo tasks')
            command(guest, 'audio stop', b'xsh> ')
            pump(guest, 0.2)
            baseline = resources(guest)
            report['baseline'] = baseline
            initial_ipc = ipc_snapshot(guest)
            report['ipc_baseline'] = initial_ipc
            for round_number in range(args.repeat):
                nonce = secrets.token_hex(16)
                cases = {
                    'parent': [
                        b'IPC_EXEC_BLOCKED receive', b'IPC_EXEC_CHILD_PASS',
                        b'IPC_EXEC_PASS failed_commit_preserved success_revoked pending_destroyed same_pid_reconnected'],
                    'lifecycle': [marker for event in ('revoke', 'close', 'exit', 'fault', 'cancel')
                                  for marker in (
                                      ('IPC_LIFECYCLE_BLOCKED ' + event + ' receive send').encode(),
                                      ('IPC_LIFECYCLE_PASS ' + event +
                                       ' blocked_both restart_authenticated stale_tokens_denied').encode())],
                    'authority': [b'IPC_AUTHORITY_PASS subject_bound attenuated redelegated revoked reply_once quota_recovered'],
                    'quota': [b'IPC_QUOTA_PASS shared_owner_budget pending_and_accepted_counted blocked_counted failure_atomic peer_isolated recovered'],
                }
                if args.suite == 'deadline':
                    cases = {'parent': [('IPC_DEADLINE_PASS ' + marker).encode() for marker in (
                        'receive_timeout peer_alive', 'send_timeout payload_preserved',
                        'immediate expired readiness_first', 'scope_and_legacy_rejected',
                        'ready_wakes_receive_send', 'close_wakes_both no_wrap timeout_final')]}
                if args.suite == 'delegation':
                    cases = {name: [('IPC_DELEGATION_PASS ' + label).encode()] for name, label in (
                        ('security', 'four_kinds unsolicited_denied full_quota receipt_local_release'),
                        ('exec', 'failed_exec_preserved receiver_exec_revoked source_exec_revoked'),
                        ('exit', 'sender_exit receipt_retained holder_release'),
                        ('recover', 'fork_not_inherited worker_exit_receipt_recovered'))}
                if args.suite == 'delegation':
                    cases.update({f'capacity{s}_{t}': [f'IPC_PROFILE_DELEGATE_PASS kind={k} sender={s} receiver={t}'.encode()
                                  for k in range(1, 5)] for s in (8, 16) for t in (8, 16)})
                if args.suite == 'handle_profile':
                    cases = {'profile': [b'IPC_HANDLE_PROFILE_EXEC_PASS',
                                         b'IPC_HANDLE_PROFILE_PASS mixed_quota fork_default thread_shared exec_reset global_grants']}
                for mode, expected in cases.items():
                    output = command(guest, 'exec-driver /bin/ipcexec.elf ' + mode + ' ' + nonce,
                                     b'kind=exited code=', timeout=90)
                    outcomes = re.findall(rb'\[wait\] pid=\d+ kind=exited code=(-?\d+)', output)
                    if (any(output.count(marker) != 1 for marker in expected) or outcomes != [b'0'] or
                            b'IPC_EXEC_FAIL' in output):
                        raise AssertionError(output[-8000:])
                    actual = resources(guest)
                    current_ipc = ipc_snapshot(guest)
                    if any(current_ipc[key] != initial_ipc[key] for key in ('pools', 'details')):
                        raise AssertionError(f'IPC resource mismatch: {current_ipc}, expected {initial_ipc}')
                    if actual != baseline:
                        raise AssertionError(f'resource mismatch {actual}, expected {baseline}')
                    report['checks'].append({'round': round_number, 'mode': mode, 'nonce': nonce,
                        'resources': actual, 'ipc_resources': current_ipc, 'status': 'passed',
                        'markers': [marker.decode() for marker in expected]})
            verify_inputs()
            report['status'] = 'passed'
    except BaseException as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        if guest:
            guest.close()
        report['evidence_files'] = [{'path': path.name, 'sha256': sha(path)}
                                    for path in sorted(out.glob('*')) if path.is_file() and path.name != 'report.json']
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS IPC', args.suite, 'runs:', len(report['checks']))


if __name__ == '__main__':
    main()
