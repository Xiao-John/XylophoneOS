#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise four bounded resource domains concurrently in one native XOS boot."""
import argparse
import json
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from f20_combined_resource_guest import files_sample, ipc_sample, net_sample
from f22_file_pager_guest import create_gate, marker_rows, receipt_from, require, spawn, wait_for
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, boot_guest, check_result, sha, write_report
from task_smoke import pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer

PROGRAM = '/bin/c23.elf'
FIXTURE = 'tests/fixtures/f23_combined_resources.cpp'
SOURCES = (FIXTURE, 'tests/fixtures/vm2/file_pager_fixture.hpp',
           'tests/f23_combined_resources_guest.py', 'tests/f20_combined_resource_guest.py',
           'tests/f20_ipc_resource_guest.py', 'tests/f20_files_resource_observation_guest.py',
           'tests/f22_file_pager_guest.py', 'tests/shell_launch_support.py',
           'tests/boot_smoke.py', 'tests/process_smoke.py', 'tests/task_smoke.py',
           'scripts/toolchain.py', 'scripts/make_work_disk.py', 'scripts/work_disk.py')
FILE_BYTES = b'f23-combined-retained'


def build_fixture(system, out):
    sdk = system / 'sdk'
    obj, elf = out / 'combined.o', out / 'combined.elf'
    compiler = tool('g++')
    with (out / 'compile.log').open('w') as log:
        subprocess.run([compiler, *COMMON_FLAGS, *X86_FLAGS, '-I', sdk / 'include',
                        '-c', ROOT / FIXTURE, '-o', obj], check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
        subprocess.run([compiler, *X86_FLAGS, '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack,-z,max-page-size=4096',
                        '-T', sdk / 'user.ld', sdk / 'crt0.o', obj, sdk / 'lib/libxos.a', '-o', elf],
                       check=True, stdout=log, stderr=subprocess.STDOUT, timeout=60)
    obj.unlink()
    return elf, sha(compiler)


def capture(guest, report, stage, live=True):
    value = {'stage': stage, 'guest': resources(guest), 'files': files_sample(guest),
             'ipc': ipc_sample(guest), 'net2': net_sample(guest, live)}
    report['samples'].append(value)
    return value


def used(sample, provider, pool):
    return sample[provider]['pools'][pool]['used']


def require_delta(before, after, provider, pool, delta):
    require(used(after, provider, pool) - used(before, provider, pool) == delta,
            f'{provider}.{pool} differs by {used(after, provider, pool) - used(before, provider, pool)}, expected {delta}')


def wait_markers(guest, marker, start, pids):
    deadline = time.monotonic() + 50
    while time.monotonic() < deadline:
        rows = marker_rows(bytes(guest.output[start:]), marker)
        if {pid for pid, _ in rows} == set(pids) and len(rows) == len(pids):
            return rows
        pump(guest, .1)
    raise AssertionError(f'{marker} did not reach all PIDs: {marker_rows(bytes(guest.output[start:]), marker)!r}')


def run_sync(guest, mode, marker, expected):
    start = len(guest.output)
    output = command(guest, f'exec-file {PROGRAM} {mode}', b'kind=exited code=', timeout=60)
    check_result(output, 0)
    pid, value = receipt_from(guest, marker, start)
    require(pid and value == expected, f'{mode} result mismatch')


def run(guest, report, port, nonce):
    boot_guest(guest)
    command(guest, 'audio stop', b'xsh> ')
    warmup = command(guest, 'net-probe 41', b'NET_USER_DRIVER_PASS', timeout=60)
    require(b'[net] close=0' in warmup, 'network warmup did not close')
    before_service = capture(guest, report, 'initial', live=False)
    output = command(guest, 'net-start 41', b'[net-start] pid=', timeout=60)
    import re
    match = re.search(rb'\[net-start\] pid=(\d+)', output)
    require(match is not None, 'missing Net2 PID')
    service = int(match[1]); guest.expect(b'[net] ready native_v2=1', timeout=60)
    idle = capture(guest, report, 'network_idle')
    require(used(idle, 'net2', 'sessions') == 1 and used(idle, 'net2', 'connections') == 0, 'Net2 idle mismatch')

    network = []
    for _ in range(8):
        start = len(guest.output)
        pid = spawn(guest, PROGRAM, ['network_hold', str(service), str(port), nonce])
        reported, grant = receipt_from(guest, 'COMBINED_NET_READY', start)
        require(pid == reported and grant and grant not in [item[1] for item in network], 'network identity mismatch')
        network.append((pid, grant))
    network_sample = capture(guest, report, 'eight_network_sessions')
    require(used(network_sample, 'net2', 'sessions') == 9 and used(network_sample, 'net2', 'connections') == 8,
            'Net2 session/connection limit mismatch')
    require_delta(idle, network_sample, 'ipc', 'grants', 8)
    require_delta(idle, network_sample, 'ipc', 'mappings', 16)
    report['checks'].append({'stage': 'network_admission', 'processes': 8, 'udp_connections': 8,
                             'readiness_grants': 8, 'mappings': 16})

    start = len(guest.output); files = spawn(guest, PROGRAM, ['files_hold'])
    require(receipt_from(guest, 'COMBINED_FILES_READY', start) == (files, 288), 'Files capacity mismatch')
    with_files = capture(guest, report, 'files_held')
    require_delta(network_sample, with_files, 'files', 'handles', 288)
    require_delta(network_sample, with_files, 'files', 'descriptions', 288)
    require(with_files['files']['pools']['objects']['capacity'] == 512, 'Files object profile mismatch')
    require(with_files['files']['pinned'] == network_sample['files']['pinned'] + 1, 'Files pin mismatch')
    report['checks'].append({'stage': 'files_admission', 'session_handles': 288,
                             'normal_handles': 287, 'pins': 1, 'extra_open': 'full', 'outputs_preserved': True})

    start = len(guest.output); ipc = spawn(guest, PROGRAM, ['ipc_hold'])
    require(receipt_from(guest, 'COMBINED_IPC_READY', start) == (ipc, 8), 'IPC worker missing')
    with_ipc = capture(guest, report, 'ipc_grants_full')
    require(used(with_ipc, 'ipc', 'grants') == 16 and with_ipc['ipc']['pools']['grants']['capacity'] == 16,
            'global grants were not actually full')
    require_delta(network_sample, with_ipc, 'ipc', 'grants', 8)
    for name in ('endpoints', 'notifications', 'wait_sets'):
        require_delta(network_sample, with_ipc, 'ipc', name, 1)

    pipes = []
    for index in range(8):
        start = len(guest.output)
        pid = spawn(guest, PROGRAM, ['pipe_hold', '/p_one' if index == 0 else '/p_all'])
        require(receipt_from(guest, 'COMBINED_PIPE_READY', start) == (pid, 8), 'pipe holder missing')
        pipes.append(pid)
    require(len(set(pipes)) == 8, 'pipe holders must be distinct')
    report['checks'].append({'stage': 'pipe_admission', 'holders': 8, 'pipes_per_holder': 8,
                             'total_held': 64, 'basis': 'successful allocations reported by each holder'})
    loaded = capture(guest, report, 'all_resources_held')
    require(used(loaded, 'ipc', 'grants') == 16 and used(loaded, 'net2', 'connections') == 8,
            'independent workloads did not stay held')
    run_sync(guest, 'pipe_full', 'COMBINED_PIPE_PROBE', 0)
    run_sync(guest, 'grant_full', 'COMBINED_GRANT_PROBE', 0)
    run_sync(guest, 'files_peer', 'COMBINED_FILES_PEER', 1)
    report['checks'].append({'stage': 'full_pool_rejections', 'pipe': 'resources', 'grant': 'resources',
                             'independent_files_read': 'passed', 'outputs_preserved': True})

    start = len(guest.output); create_gate(guest, '/p_test')
    wait_markers(guest, 'COMBINED_PIPE_PROGRESS', start, pipes)
    start = len(guest.output); create_gate(guest, '/i_test')
    require(receipt_from(guest, 'COMBINED_IPC_PROGRESS', start) == (ipc, 1), 'IPC signal did not progress')
    start = len(guest.output); create_gate(guest, '/n_test')
    wait_markers(guest, 'COMBINED_NET_PROGRESS', start, [pid for pid, _ in network])
    report['checks'].append({'stage': 'independent_progress', 'pipe_roundtrips': 8,
                             'ipc_notification_bits': 1, 'udp_echoes': 8})
    capture(guest, report, 'independent_progress_under_pressure')

    start = len(guest.output); create_gate(guest, '/i_one')
    require(receipt_from(guest, 'COMBINED_IPC_RETURNED', start) == (ipc, 1), 'IPC release missing')
    one_grant = capture(guest, report, 'one_grant_returned')
    require(used(one_grant, 'ipc', 'grants') == 15, 'grant credit did not return')
    run_sync(guest, 'grant_free', 'COMBINED_GRANT_PROBE', 1)
    create_gate(guest, '/p_one'); wait_for(guest, pipes[0], 'exited')
    run_sync(guest, 'pipe_free', 'COMBINED_PIPE_PROBE', 1)
    start = len(guest.output); create_gate(guest, '/f_one')
    require(receipt_from(guest, 'COMBINED_FILES_REUSED', start) == (files, 288), 'Files slot reuse failed')
    report['checks'].append({'stage': 'credits_reused', 'grant': 'passed', 'pipe': 'passed',
                             'files': 'passed', 'old_files_token': 'rejected'})
    capture(guest, report, 'credits_reused')

    create_gate(guest, '/i_end'); wait_for(guest, ipc, 'exited')
    create_gate(guest, '/f_end'); wait_for(guest, files, 'exited')
    create_gate(guest, '/p_all')
    for pid in pipes[1:]: wait_for(guest, pid, 'exited')
    create_gate(guest, '/n_end')
    for pid, _ in network: wait_for(guest, pid, 'exited')
    for _ in range(30):
        settled = capture(guest, report, 'clients_reclaimed')
        if settled['ipc']['pools'] == idle['ipc']['pools'] and settled['ipc']['detail'] == idle['ipc']['detail']:
            break
        pump(guest, .1)
    require(settled['ipc']['pools'] == idle['ipc']['pools'] and settled['ipc']['detail'] == idle['ipc']['detail'],
            'IPC resources failed to return to idle')
    require(used(settled, 'net2', 'sessions') == 1 and used(settled, 'net2', 'connections') == 0, 'Net2 did not drain')
    for name in ('handles', 'descriptions', 'objects'):
        require(used(settled, 'files', name) == used(idle, 'files', name), f'Files {name} did not return')
    stopped = command(guest, 'net-stop', b'kind=exited code=0', timeout=30); check_result(stopped, 0)
    for _ in range(30):
        final = capture(guest, report, 'network_stopped', live=False)
        if final['guest'] == before_service['guest'] and final['ipc']['pools'] == before_service['ipc']['pools']:
            break
        pump(guest, .1)
    require(final['guest'] == before_service['guest'] and final['ipc']['pools'] == before_service['ipc']['pools'],
            'final guest or IPC baseline mismatch')
    report['processes'] = {'net2': service, 'network': [pid for pid, _ in network],
                           'files': files, 'ipc': ipc, 'pipes': pipes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--system-source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(strict=True), args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'samples': [], 'checks': [], 'scope': '1 vCPU native, simultaneous bounded workloads',
              'ecs_reference': {'vcpu': 4, 'memory_gib': 8, 'disk_gib': 40, 'qualification': 'not_run'},
              'not_run': ['SMP', 'running WeChat', 'ECS mixed workload', 'Net2 crash recovery', 'long duration'],
              'sample_basis': 'sequential samples; no continuous global peak'}
    guest = None
    try:
        manifest = bind_system(system, args.system_source.resolve())
        require('net_lwip_inputs.json' in manifest['artifacts'], 'system lacks locked lwIP')
        require(manifest['resource_capacity']['file_handles_per_session'] == 288, 'system needs Files 288 profile')
        require(manifest['resource_capacity']['file_objects_system'] == 512, 'system needs Files 512 object profile')
        inputs = {name: sha(ROOT / name) for name in SOURCES}
        elf, compiler_hash = build_fixture(system, output)
        report['inputs'] = {'sources': inputs, 'build_id': manifest['build_id'],
                            'system_manifest': sha(system / 'manifest.json'), 'sdk_manifest': sha(system / 'sdk/manifest.json'),
                            'iso': manifest['artifacts']['xos-install.iso']['sha256'], 'fixture': sha(elf),
                            'compiler': compiler_hash}
        nonce = secrets.token_hex(16)
        with tempfile.TemporaryDirectory(prefix='f23_combined_', dir=output) as temp:
            disk, seed = Path(temp) / 'work.img', Path(temp) / 'seed'
            seed.write_bytes(FILE_BYTES); create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin'); transfer(disk, 'import', PROGRAM, elf)
            transfer(disk, 'import', '/f23dat', seed)
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
                server.bind(('127.0.0.1', 0)); server.settimeout(.2)
                stop = threading.Event(); echo = {'count': 0, 'error': None}
                def serve():
                    while not stop.is_set():
                        try: data, peer = server.recvfrom(2048)
                        except socket.timeout: continue
                        except OSError as error: echo['error'] = str(error); return
                        if data != nonce.encode(): echo['error'] = 'unexpected datagram'; return
                        try: server.sendto(data, peer)
                        except OSError as error: echo['error'] = str(error); return
                        echo['count'] += 1
                thread = threading.Thread(target=serve, daemon=True); thread.start()
                try:
                    guest = Guest(system / 'xos-install.iso', 'f23_combined', work_disk=disk,
                                  network=True, qmp_enabled=False, log_dir=output)
                    report['qemu'] = {'command': guest.command, 'sha256': sha(guest.command[0]),
                                      'version': subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0],
                                      'disk_logical_bytes': disk.stat().st_size, 'disk_allocated_before': disk.stat().st_blocks * 512}
                    run(guest, report, server.getsockname()[1], nonce)
                    require(echo['count'] == 8 and not echo['error'], f'echo peer mismatch: {echo!r}')
                    require(sha(guest.command[0]) == report['qemu']['sha256'], 'QEMU changed during guest')
                finally:
                    if guest: guest.close(); (output / 'guest_serial.log').write_bytes(guest.output)
                    stop.set(); thread.join(timeout=3)
                    report['echo'] = echo
                    report.setdefault('qemu', {})['disk_allocated_after'] = disk.stat().st_blocks * 512
        require(bind_system(system, args.system_source.resolve()) == manifest, 'system changed during guest')
        require(inputs == {name: sha(ROOT / name) for name in SOURCES} and sha(elf) == report['inputs']['fixture'],
                'runner or fixture inputs changed')
        report['status'] = 'passed'
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error); raise
    finally:
        write_report(output / 'report.json', report)
    print('PASS F23 combined resources with network echo and reclamation')


if __name__ == '__main__':
    main()
