#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Read Files, IPC, Net2 and Mobius resource usage in one bound XOS boot."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))

from boot_smoke import Guest
from build_mobius_multiwindow_probe import INPUTS as MOBIUS_INPUTS
from build_net_lifecycle_probe import INPUTS as NET_INPUTS
from f20_files_resource_observation_guest import operator_sample
from f20_ipc_resource_guest import snapshot as ipc_snapshot
from make_work_disk import create_fat32
from process_smoke import command, resources
from shell_launch_support import bind_system, check_result, sha, write_report
from task_smoke import pump, send_bytes
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer
from xos_app import tree_receipt


FILES_POOLS = ('sessions', 'handles', 'descriptions', 'objects')
IPC_POOLS = ('endpoints', 'notifications', 'wait_sets', 'grants', 'mappings', 'calls')
MOBIUS_POOLS = ('grants', 'attached', 'sessions', 'windows', 'drawables', 'pending_inputs')
FILES_SOURCE = 'tests/fixtures/file_semantics/files_resource_observation_guest.cpp'
IPC_SOURCE = 'tests/fixtures/ipc_v1/f20_resource_worker.cpp'
FIXTURE_INPUTS = (
    FILES_SOURCE, IPC_SOURCE, *MOBIUS_INPUTS, *NET_INPUTS,
    'tests/f20_files_resource_observation_guest.py', 'tests/f20_ipc_resource_guest.py',
)


def pools(keys, used, capacities):
    result = {}
    for name, current, limit in zip(keys, used, capacities, strict=True):
        if not 0 <= current <= limit or limit == 0:
            raise AssertionError(f'{name}: invalid observed usage {current}/{limit}')
        result[name] = {'used': current, 'capacity': limit}
    return result


def files_sample(guest):
    sample = operator_sample(guest)
    used, limits = sample.pop('used'), sample.pop('limits')
    return {'status': 'observed', 'pools': pools(FILES_POOLS, used, limits), **sample}


def ipc_sample(guest):
    sample = ipc_snapshot(guest)
    counts, detail = sample['pools'], sample['details']
    return {'status': 'observed', 'observed_ns': sample['at_ns'],
            'pools': pools(IPC_POOLS, counts[::2], counts[1::2]),
            'detail': dict(zip(('queued', 'delivered', 'backing_pages', 'mapped_pages'),
                               detail, strict=True))}


def net_sample(guest, live):
    expected = b'[net-resources]' if live else b'net: no owned service'
    output = command(guest, 'net-info', expected, timeout=15)
    if not live:
        if b'[net-resources]' in output or b'[net-info]' in output:
            raise AssertionError(f'absent Net2 returned capacity: {output!r}')
        return {'status': 'unavailable', 'reason': 'no_owned_service'}
    row = re.search(
        rb'\[net-resources\] sessions_used=(\d+) session_capacity=(\d+) application_session_capacity=(\d+) '
        rb'connections_used=(\d+) connection_capacity=(\d+) connections_per_session=(\d+) '
        rb'payload_bytes=(\d+) receive_drops=(\d+)\r?\n', output)
    if not row:
        raise AssertionError(f'incomplete Net2 resource sample: {output!r}')
    sessions, session_limit, app_limit, connections, connection_limit, per_session, payload, drops = map(int, row.groups())
    if app_limit + 1 != session_limit or not (per_session and payload):
        raise AssertionError(f'Net2 query roles or capacity inconsistent: {row[0]!r}')
    return {'status': 'observed',
            'pools': pools(('sessions', 'connections'), (sessions, connections),
                           (session_limit, connection_limit)),
            'application_session_capacity': app_limit, 'connections_per_session': per_session,
            'payload_bytes': payload, 'receive_drops': drops,
            'sampling_time': 'not_in_provider_response'}


def mobius_sample(guest, live):
    expected = b'[mobius-resources] sampled_at_ns=' if live else b'[mobius-resources] unavailable error='
    output = command(guest, 'interactium-resources', expected, timeout=15)
    if not live:
        absent = re.search(rb'\[mobius-resources\] unavailable error=(-[1-9]\d*)\r?\n', output)
        if not absent or b'sampled_at_ns=' in output:
            raise AssertionError(f'expected unavailable Mobius sample: {output!r}')
        return {'status': 'unavailable', 'error': int(absent[1])}
    row = re.search(
        rb'\[mobius-resources\] sampled_at_ns=(\d+) grants=(\d+)/(\d+) attached=(\d+)/(\d+) '
        rb'sessions=(\d+)/(\d+) windows=(\d+)/(\d+) drawables=(\d+)/(\d+) pending_inputs=(\d+)/(\d+)\r?\n',
        output)
    if not row:
        raise AssertionError(f'incomplete Mobius resource sample: {output!r}')
    counts = list(map(int, row.groups()[1:]))
    return {'status': 'observed', 'observed_ns': int(row[1]),
            'pools': pools(MOBIUS_POOLS, counts[::2], counts[1::2])}


def collect(guest, report, stage, *, live):
    sample = {'stage': stage}
    report['samples'].append(sample)
    sample['files'] = files_sample(guest)
    sample['ipc'] = ipc_sample(guest)
    sample['net2'] = net_sample(guest, live)
    sample['mobius'] = mobius_sample(guest, live)
    return sample


def expect_usage(sample, provider, **expected):
    observed = sample[provider]['pools']
    for key, value in expected.items():
        if observed[key]['used'] != value:
            raise AssertionError(f'{sample["stage"]}: {provider}.{key} usage {observed[key]["used"]}, expected {value}')


def spawn(guest, line, ready):
    start = len(guest.output)
    output = command(guest, line, b'[loader] started pid=', timeout=30)
    match = re.search(rb'\[loader\] started pid=(\d+)', output)
    if not match:
        raise AssertionError(f'worker did not launch: {output!r}')
    pid = int(match[1])
    marker = ready.replace(b'{pid}', str(pid).encode())
    guest.expect(marker, start=start, timeout=20)
    guest.expect(b'\n', start=guest.output.find(marker, start), timeout=15)
    return pid


def kill_and_wait(guest, pid):
    command(guest, f'kill {pid}', b'kill: accepted')
    command(guest, f'wait {pid}', f'[wait] pid={pid} kind=killed'.encode(), timeout=30)


def sample_peaks(samples):
    maxima = {}
    for sample in samples:
        for provider in ('files', 'ipc', 'net2', 'mobius'):
            if sample[provider]['status'] != 'observed':
                continue
            values = maxima.setdefault(provider, {})
            for key, count in sample[provider]['pools'].items():
                values[key] = max(values.get(key, 0), count['used'])
    return maxima


def run(guest, report, policy):
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'audio: service stopped')
    pump(guest, .5)
    collect(guest, report, 'services_absent', live=False)

    warmup = command(guest, 'net-probe 41', b'NET_USER_DRIVER_PASS', timeout=60)
    if b'[net] close=0' not in warmup:
        raise AssertionError('Net2 warmup failed to reset the user driver')
    initial = resources(guest)
    started = command(guest, 'net-start 41', b'[net-start] pid=', timeout=60)
    network = re.search(rb'\[net-start\] pid=(\d+)', started)
    if not network:
        raise AssertionError(f'missing Net2 process: {started!r}')
    guest.expect(b'[net] ready native_v2=1', timeout=60)
    started = command(guest, 'interactium-start', b'[interactium-service] ready', timeout=45)
    desktop = re.search(rb'\[interactium-start\] pid=(\d+) display=(\d+)', started)
    if not desktop:
        raise AssertionError(f'missing Mobius/display process identities: {started!r}')
    compositor, display = map(int, desktop.groups())
    services_idle = collect(guest, report, 'services_live_idle', live=True)
    expect_usage(services_idle, 'net2', sessions=1, connections=0)
    expect_usage(services_idle, 'mobius', **dict.fromkeys(MOBIUS_POOLS, 0))

    network_worker = spawn(guest, f'spawn-file /bin/netlife.elf hold {int(network[1])}',
                           b'NET_HOLD_READY pid={pid} ')
    desktop_worker = spawn(guest, f'interactium-run --background /bin/mobwin.elf saturate {compositor}',
                           b'MOBIUS_SATURATED role=saturate')
    active_baseline = resources(guest)
    active = collect(guest, report, 'services_live_with_clients', live=True)
    expect_usage(active, 'net2', sessions=2, connections=2)
    drawable_capacity = services_idle['mobius']['pools']['drawables']['capacity']
    expect_usage(active, 'mobius', grants=1, attached=1, sessions=1, windows=drawable_capacity,
                 drawables=drawable_capacity, pending_inputs=0)

    ipc_worker = spawn(guest, 'spawn-file /bin/ipc_resources.elf mixed', b'F20_IPC_RESOURCES_HELD')
    files_worker = spawn(guest, 'spawn-file /bin/files_observation.elf', b'F20_FILES_GUEST_HELD')
    loaded = collect(guest, report, 'files_saturated_with_ipc_objects_and_live_services', live=True)

    handle_limit = policy['file_handles_per_session']
    expected_capacities = {
        'sessions': policy['file_sessions'],
        'handles': policy['file_sessions'] * handle_limit,
        'descriptions': policy['file_descriptions_system'],
        'objects': policy['file_objects_system'],
    }
    for point in (active, loaded):
        if {name: count['capacity'] for name, count in point['files']['pools'].items()} != expected_capacities:
            raise AssertionError('Files producer limits differ from the bound resource profile')
        if not point['files']['mounted'] or point['files']['recovery_failed']:
            raise AssertionError('Files producer reported an unhealthy mount')
    after_files = {name: count['used'] for name, count in active['files']['pools'].items()}
    after_files['sessions'] += 2
    after_files['handles'] += handle_limit
    after_files['descriptions'] += handle_limit
    expect_usage(loaded, 'files', **after_files)
    # The worker reached its per-session handle limit and verified the
    # next open returned full. The aggregate description pool still has room.
    if after_files['descriptions'] >= expected_capacities['descriptions']:
        raise AssertionError('the global Files description pool exhausted unexpectedly')
    report['files_pressure'] = {
        'exhausted_scope': 'worker_session_handles',
        'limit': handle_limit,
        'global_open_description_headroom_during_test':
            expected_capacities['descriptions'] - after_files['descriptions'],
    }
    after_ipc = {name: count['used'] for name, count in active['ipc']['pools'].items()}
    for name in ('notifications', 'wait_sets', 'grants', 'mappings'):
        after_ipc[name] += 1
    expect_usage(loaded, 'ipc', **after_ipc)
    for name in ('backing_pages', 'mapped_pages'):
        if loaded['ipc']['detail'][name] != active['ipc']['detail'][name] + 1:
            raise AssertionError(f'live grant failed to account for one {name} page')
    for provider in ('net2', 'mobius'):
        if loaded[provider]['pools'] != active[provider]['pools']:
            raise AssertionError(f'{provider} did not retain the independent client during pressure')

    start = len(guest.output)
    command(guest, 'mkdir /f20_release', b'[files] directory created')
    command(guest, f'wait {files_worker}', f'[wait] pid={files_worker} kind=exited code=0'.encode(), timeout=30)
    check_result(bytes(guest.output[start:]), 0, (b'F20_FILES_GUEST_OK handles_released rejection_preserved',))
    kill_and_wait(guest, ipc_worker)
    pump(guest, .5)
    reclaimed = collect(guest, report, 'files_and_ipc_reclaimed_services_still_live', live=True)
    for provider in ('files', 'ipc', 'net2', 'mobius'):
        if reclaimed[provider]['pools'] != active[provider]['pools']:
            raise AssertionError(f'{provider} pools diverged after worker reclamation')
    if reclaimed['ipc']['detail'] != active['ipc']['detail'] or resources(guest) != active_baseline:
        raise AssertionError('grant pages or global free pages/tasks/completions failed to reclaim')

    kill_and_wait(guest, network_worker)
    kill_and_wait(guest, desktop_worker)
    pump(guest, .5)
    disconnected = collect(guest, report, 'service_clients_reclaimed', live=True)
    expect_usage(disconnected, 'net2', sessions=1, connections=0)
    # A disconnected launch grant can stay in the owner's registry until
    # the controller revokes it. The session and the physical surfaces must return.
    expect_usage(disconnected, 'mobius', attached=0, sessions=0, windows=0, drawables=0, pending_inputs=0)
    stopped = command(guest, 'net-stop', b'kind=exited code=0', timeout=30)
    check_result(stopped, 0)
    kill_and_wait(guest, compositor)
    kill_and_wait(guest, display)
    for _ in range(30):
        final = resources(guest)
        if final == initial:
            break
        pump(guest, .1)
    if final != initial:
        raise AssertionError(f'global resources changed after service stop: {initial} -> {final}')
    collect(guest, report, 'services_unavailable_after_stop', live=False)
    report.update(initial_and_final_global_resources=initial, live_client_global_resources=active_baseline,
                  observed_sample_peaks=sample_peaks(report['samples']))
    for provider in ('files', 'ipc', 'mobius'):
        times = [point[provider]['observed_ns'] for point in report['samples']
                 if point[provider]['status'] == 'observed']
        if times != sorted(times):
            raise AssertionError(f'{provider} observation times moved backwards')


def build_fixtures(system, out):
    sdk = system / 'sdk'
    binaries = {}
    for name, script, artifact, inputs in (
        ('mobwin', 'build_mobius_multiwindow_probe.py', 'mobius_multiwindow.elf', MOBIUS_INPUTS),
        ('netlife', 'build_net_lifecycle_probe.py', 'net_lifecycle_probe.elf', NET_INPUTS),
    ):
        directory = out / name
        subprocess.run([sys.executable, str(ROOT / 'scripts' / script), '--sdk', str(sdk),
                        '--output', str(directory)], check=True)
        receipt = json.loads((directory / 'receipt.json').read_text())
        binary = directory / artifact
        if (receipt['sources'] != {name: sha(ROOT / name) for name in inputs}
                or receipt['sdk_tree_sha256'] != tree_receipt(sdk)[0] or receipt['libc_linked']
                or receipt['artifacts'].get(artifact) != sha(binary)):
            raise ValueError(f'{name} fixture, source or SDK digest differs')
        binaries[name] = binary
    for name, source in (('files_observation', FILES_SOURCE), ('ipc_resources', IPC_SOURCE)):
        binary = out / (name + '.elf')
        subprocess.run([tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-I', str(sdk / 'include'),
                        str(ROOT / source), '-nostdlib', '-static', '-no-pie',
                        '-Wl,--build-id=none,--no-undefined,--fatal-warnings,-z,noexecstack',
                        '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'),
                        str(sdk / 'lib/libxos.a'), '-o', str(binary)], check=True)
        binaries[name] = binary
    return binaries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, out = args.system.resolve(strict=True), args.output.resolve()
    out.relative_to(ROOT / 'build')
    manifest = bind_system(system)
    if 'net_lwip_inputs.json' not in manifest['artifacts']:
        raise ValueError('combined test requires the locked Net2 lwIP image')
    inputs = {name: sha(ROOT / name) for name in (*FIXTURE_INPUTS, str(Path(__file__).resolve().relative_to(ROOT)))}
    report = {'status': 'failed', 'build_id': manifest['build_id'], 'inputs': inputs, 'samples': [],
              'system_manifest_sha256': sha(system / 'manifest.json'),
              'sdk_manifest_sha256': sha(system / 'sdk/manifest.json'),
              'iso_sha256': sha(system / 'xos-install.iso'),
              'peak_basis': 'maximum across recorded sequential samples, independent providers',
              'ecs_reference': {'vcpu': 4, 'memory_gib': 8, 'disk_gib': 40, 'qualification': 'not_run'}}
    out.mkdir(parents=True, exist_ok=False)
    try:
        binaries = build_fixtures(system, out)
        report['probe_sha256'] = {name: sha(path) for name, path in binaries.items()}
        with tempfile.TemporaryDirectory(prefix='xos_f20_combined_') as temp:
            disk = Path(temp) / 'work.img'
            create_fat32(disk, 512)
            transfer(disk, 'mkdir', '/bin')
            for name, path in binaries.items():
                transfer(disk, 'import', '/bin/' + name + '.elf', path)
            guest = Guest(system / 'xos-install.iso', 'f20_combined', work_disk=disk,
                          network=True, qmp_enabled=False, log_dir=out)
            try:
                report['qemu'] = {
                    'version': subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0],
                    'machine': guest.command[guest.command.index('-machine') + 1],
                    'accelerator': guest.command[guest.command.index('-accel') + 1],
                    'smp': guest.command[guest.command.index('-smp') + 1],
                    'memory': guest.command[guest.command.index('-m') + 1],
                    'work_disk_bytes': disk.stat().st_size,
                    'work_disk_allocated_bytes_before': disk.stat().st_blocks * 512,
                }
                run(guest, report, manifest['resource_capacity'])
            finally:
                guest.close()
                report['qemu']['work_disk_allocated_bytes_after'] = disk.stat().st_blocks * 512
        if (bind_system(system) != manifest or inputs != {name: sha(ROOT / name) for name in inputs}
                or report['probe_sha256'] != {name: sha(path) for name, path in binaries.items()}):
            raise AssertionError('bound system, source or fixture changed')
        report['status'] = 'passed'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        write_report(out / 'report.json', report)
    print('PASS F20 combined Files, IPC, Net2 and Mobius guest resource observation')


if __name__ == '__main__':
    main()
