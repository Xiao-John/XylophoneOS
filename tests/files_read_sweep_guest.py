#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure pinned reads, then check new readers, concurrent progress and reclamation."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'scripts'))
from boot_smoke import Guest
from f20_files_resource_observation_guest import operator_sample
from graphics_guest import start_graphics
from make_work_disk import make_image
from process_smoke import command, resources
from release_launcher import storage_backend
from shell_launch_support import bind_system, sha
from task_smoke import send_bytes
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


def pools(guest):
    state = operator_sample(guest)
    assert state['mounted'] and not state['recovery_failed']
    return state['used'], state['pinned'], state['closing']


def completed(guest):
    data = command(guest, 'files-resources', b'[storage-queue]')
    assert b'[storage] backend=virtio ' in data and b'ready=1 failed=0' in data
    queue = re.search(rb'\[storage-queue\].* in_flight=0 .* submitted=(\d+) completed=(\d+) failures=0', data)
    assert queue and queue[1] == queue[2], data[-500:]
    return int(queue[2])


def read_once(guest, competing=False, measure_queue=False, *, snapshot=False):
    if measure_queue:
        initial = completed(guest)
    began = time.monotonic()
    data = command(guest, 'exec-file /reader.elf once', b'kind=exited', timeout=180)
    elapsed = time.monotonic() - began
    start = data.index(b'STREAM_FOREGROUND')
    if snapshot:
        assert b'SNAPSHOT_CHECKS_PASSED' in data[:start]
    end = data.index(b'STREAM_PASSED', start)
    assert b'kind=exited code=0' in data[end:], data[-500:]
    if competing:
        assert b'STREAM_PROGRESS' in data[start:end], data[-500:]
    result = {'command_wall_s': round(elapsed, 3)}
    if measure_queue:
        result['command_requests'] = completed(guest) - initial
        assert result['command_requests'] > 0
    if not competing:
        # The background actor can write to the same console between fragments.
        result['read_ns'] = int(re.search(rb'STREAM_PASSED elapsed_ns=(\d+)\r?\n', data)[1])
        assert result['read_ns'] > 0
    return result


def run(guest, report, rounds):
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'audio: service stopped')
    # SMP demo shutdown may return before the last task is reclaimed.
    deadline = time.monotonic() + 15
    before = resources(guest)
    while before[1:] != (2, 0):
        if time.monotonic() >= deadline:
            raise AssertionError(('demo shutdown did not settle', before))
        before = resources(guest)
    services = start_graphics(guest)
    baseline = resources(guest), pools(guest)
    report.update(before_graphics=before, with_graphics=baseline, samples=[])
    for _ in range(rounds):
        report['samples'].append(read_once(guest, measure_queue=report['backend'] == 'virtio',
                                           snapshot=report['snapshot']))
        assert (resources(guest), pools(guest)) == baseline
    start = len(guest.output)
    data = command(guest, 'spawn-file /reader.elf repeat', b'[loader] started pid=', timeout=90)
    pid = int(re.search(rb'\[loader\] started pid=(\d+)', data)[1])
    guest.expect(b'STREAM_PROGRESS', start=start, timeout=60)
    active = pools(guest)
    assert active[0][0] > baseline[1][0][0] and active[1] > baseline[1][1]
    report['overlap'] = read_once(guest, True, snapshot=report['snapshot'])
    command(guest, 'kill ' + str(pid), b'kill: accepted')
    command(guest, 'wait ' + str(pid), b'kind=killed code=-9')
    report['after_kill'] = resources(guest), pools(guest)
    assert report['after_kill'] == baseline
    report['reopened'] = read_once(guest, snapshot=report['snapshot'])
    assert (resources(guest), pools(guest)) == baseline
    display, compositor = services
    command(guest, f'kill {compositor}', b'kill: accepted')
    command(guest, f'wait {compositor}', b'kind=killed code=-9')
    # On SMP the display's own shutdown notice can split the child's wait line.
    stopped = command(guest, 'exec gfxdemo stop', b'xsh> ')
    normalized = re.sub(rb'\[display-service\] stopped\r?\n', b'', stopped, count=1)
    reclaim = rb'\[task\] event=reclaimed pid=' + str(display).encode() + rb' pages=\d+\r?\n'
    normalized = re.sub(reclaim, b'', normalized, count=1)
    helper = re.search(rb'\[loader\] started pid=(\d+) image=gfxdemo', normalized)[1]
    assert b'[wait] pid=' + helper + b' kind=exited code=0\n' in normalized.replace(b'\r\n', b'\n'), stopped
    command(guest, f'wait {display}', b'kind=exited code=0')
    report['after_graphics'] = resources(guest)
    assert report['after_graphics'] == before


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--source', type=Path, default=root)
    parser.add_argument('--backend', choices=('ata', 'virtio'))
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    parser.add_argument('--rounds', type=int, choices=range(1, 11), default=3)
    parser.add_argument('--snapshot', action='store_true', help='exercise Files op46 immutable grants')
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    out = args.output.resolve()
    source = args.source.resolve(strict=True)
    manifest = bind_system(system, source)
    storage = manifest['storage_backend']
    args.backend = args.backend or storage_backend(storage)
    expected = {'ata': ('ata_primary_master', 0, 'dma_denied'),
                'virtio': ('virtio_blk_modern', 49, 'trusted_device_no_iommu')}
    if (storage['backend'], storage['pci_instance'], storage['dma_remapping']) != expected.get(args.backend):
        raise ValueError('unexpected storage configuration')
    sdk = system / 'sdk'
    fixture = root / 'tests/fixtures/file_semantics/files_read_sweep.cpp'
    inputs = (Path(__file__).resolve(), fixture)
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cpus': args.cpus, 'system_build_id': manifest['build_id'], 'backend': args.backend,
              'snapshot': args.snapshot, 'inputs': {str(path.relative_to(root)): sha(path) for path in inputs},
              'system_manifest_sha256': sha(system / 'manifest.json'),
              'sdk_manifest_sha256': sha(sdk / 'manifest.json'), 'iso_sha256': sha(system / 'xos-install.iso')}
    binary = out / 'reader.elf'
    try:
        build = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS, *(['-DXOS_TEST_PIN_SNAPSHOT'] if args.snapshot else []),
                 '-I', str(sdk / 'include'), str(fixture),
                 '-nostdlib', '-static', '-no-pie', '-Wl,--build-id=none,--strip-debug,--no-undefined,--fatal-warnings,-z,noexecstack',
                 '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), str(sdk / 'lib/libxos.a'), '-o', str(binary)]
        with (out / 'compile.log').open('w') as log:
            subprocess.run(build, stdout=log, stderr=subprocess.STDOUT, check=True)
            # Strip local FILE symbols as well as DWARF so the same fixture
            # is byte-identical across independently built source directories.
            subprocess.run([tool('objcopy'), '--strip-debug', str(binary)],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        report['elf_sha256'] = sha(binary)
        with TemporaryDirectory(dir=out) as temporary:
            disk = Path(temporary) / 'work.img'
            disk.write_bytes(make_image())
            payload = Path(temporary) / 'payload.bin'
            payload.write_bytes(bytes((i ^ (i >> 8) ^ (i >> 16)) & 255 for i in range(2 * 1024 * 1024 + 3)))
            transfer(disk, 'import', '/payload.bin', payload)
            transfer(disk, 'import', '/reader.elf', binary)
            report['disk_sha256'] = sha(disk)
            guest = Guest(system / 'xos-install.iso', 'read', cpus=args.cpus, log_dir=out, work_disk=disk,
                          work_disk_backend=args.backend)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                run(guest, report, args.rounds)
            finally:
                guest.close()
                report['serial_sha256'] = sha(out / 'read_serial.log')
        if bind_system(system, source) != manifest or report['inputs'] != {
                str(path.relative_to(root)): sha(path) for path in inputs} or sha(binary) != report['elf_sha256']:
            raise ValueError('guest inputs changed during qualification')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS pinned reads, overlapping clients, kill, reopen and exact resource recovery', args.cpus)


if __name__ == '__main__':
    main()
