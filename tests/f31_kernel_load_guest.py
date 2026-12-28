#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Recompile a deleted kernel object on the new BIOS image while using the shell."""
import argparse
from pathlib import Path
import re
import tempfile
import time

from f31_kernel_rebuild_guest import (MAKE, MEDIA, build_inputs, compare_bootstrap, copy_disk, exercise,
                                      load_report, record, stages, start_product, verify_media)
from f31_native_rebuild_guest import INSTALLED_SOURCE, WC
from f20_files_resource_observation_guest import operator_sample
from f20_ipc_resource_guest import snapshot as ipc_sample
from glibc_release_packages_guest import command
from package_p2_faults import resources
from prepare_glibc_gnu_seed import verify_installed
from process_wait_any_guest import verify_system_identity
from shell_launch_support import check_result
from task_smoke import pump
from xypm_format import require, sha_file
from xypm_image import Disk

SOURCE = '/src/kernel/core/memory.cpp'


def observe(guest, stage):
    stamp = time.monotonic()
    counters = list(resources(guest))
    response_ms = round(1000 * (time.monotonic() - stamp), 3)
    files = operator_sample(guest)
    require(files['mounted'] == 1 and not files['recovery_failed'], 'work volume unavailable')
    return {'stage': stage, 'resources': counters, 'stats_response_ms': response_ms,
            'files': files, 'ipc': ipc_sample(guest)}


def child_pid(guest, parent, start):
    field = f' parent={parent}'.encode()
    guest.expect_any((field + b'\r\n', field + b'\n'), start=start, timeout=300)
    match = re.search(rb'\[process\] event=started pid=(\d+)' + field + rb'\r?\n', guest.output[start:])
    require(match is not None, 'missing compiler process in the boot trace')
    return int(match[1])


def foreground(guest, name, expected, code, checks):
    stamp = time.monotonic()
    result = command(guest, name, expected, timeout=180)
    elapsed = round(1000 * (time.monotonic() - stamp), 3)
    if code is not None:
        check_result(result, code)
    require(all(marker in result for marker in checks), 'foreground command failed: ' + name)
    return {'command': name, 'expected': expected.decode(), 'exit_code': code, 'response_ms': elapsed}


def under_load(guest, stage, target):
    before = stage['before'] = observe(guest, 'idle')
    start = len(guest.output)
    begin = time.monotonic()
    launch = 'spawn-command ' + MAKE + target
    result = command(guest, launch, b'[loader] started pid=', timeout=120)
    match = re.search(rb'\[loader\] started pid=(\d+) file=/usr/bin/gmake', result)
    require(match is not None, 'background GNU Make launch failed')
    make = int(match[1])
    compiler = child_pid(guest, make, start)
    frontend = child_pid(guest, compiler, start)
    stage['background'] = {'command': launch, 'make_pid': make, 'compiler_pid': compiler,
                           'frontend_pid': frontend, 'target': target, 'source': SOURCE}
    marker = f'[task] event=reclaimed pid={make} '.encode()

    def active():
        return guest.output.find(marker, start) < 0

    data = WC.read_bytes()
    count = '%d %d %d %s' % (data.count(b'\n'), len(data.split()), len(data), INSTALLED_SOURCE)
    operations = (
        ('exec demo f31', b'kind=exited code=42', 42, (b'arg[1]=f31', b'handles=checked')),
        ('exec-file /out/b/wc ' + INSTALLED_SOURCE, b'kind=exited code=0', 0, (count.encode(),)),
        ('exec fault readonly', b'kind=faulted code=0', None, (b'vector=14',)),
    )
    samples = stage['samples'] = []
    actions = stage['foreground'] = []
    for operation in operations:
        samples.append(observe(guest, 'compiling' if active() else 'awaiting_wait'))
        action = foreground(guest, *operation)
        action['finished_before_make_reclaim'] = active()
        actions.append(action)
    # Use bounded samples. A maximum among these observations is not a
    # continuously measured system peak, and the three sources are sequential.
    for _ in range(12):
        if not active():
            break
        pump(guest, 3)
        if active():
            samples.append(observe(guest, 'compiling'))
    exercise(guest, stage, f'wait {make}', expected=f'[wait] pid={make} kind=exited code=0'.encode(),
             timeout=7200)
    stage['background']['seconds_to_wait'] = round(time.monotonic() - begin, 3)
    trace = guest.output[start:]
    require((' -c ' + SOURCE + ' -o /kernel/' + target).encode() in trace, 'wrong source or output')
    require(any(item['finished_before_make_reclaim'] for item in actions), 'no foreground overlap')
    require(any(item['resources'][1] > stage['baseline'][1] for item in samples), 'no live build sample')
    exercise(guest, stage, 'sync', expected=b'[files] sync=ok', code=None)
    after = stage['after'] = observe(guest, 'recovered')
    require(before['resources'] == after['resources'] == stage['baseline']
            and all(before['files'][key] == after['files'][key] for key in ('used', 'closing', 'pinned'))
            and all(before['ipc'][key] == after['ipc'][key] for key in ('pools', 'details')),
            'resources did not return to the original idle state')
    stage['observations'] = {
        'samples': len(samples),
        'min_free_pages': min(row['resources'][0] for row in samples),
        'max_tasks': max(row['resources'][1] for row in samples),
        'max_stats_response_ms': max(row['stats_response_ms'] for row in samples),
        'max_files_used': [max(row['files']['used'][i] for row in samples) for i in range(4)],
        'max_ipc_used': [max(row['ipc']['pools'][i] for row in samples) for i in range(0, 12, 2)],
    }


def run(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    result = {'status': 'in_progress', 'runner_sha256': sha_file(Path(__file__))}
    try:
        base = load_report(args.kernel / 'report.json')
        with tempfile.TemporaryDirectory(dir=output) as directory:
            work = Path(directory)
            components, seed, _, binding = build_inputs(args, work)
            plan = list(stages(binding['units']))
            require(base['status'] == 'passed_native_kernel_boot' and base['binding'] == binding
                    and [step['name'] for step in base['stages']] == [name for name, _, _ in plan]
                    and [boot['cpus'] for boot in base['boots']] == [1, 4]
                    and compare_bootstrap(args.system, args.kernel, binding) == base['comparison']
                    and verify_media(args.kernel, binding) == base['layout'], 'kernel results differ')
            image = args.kernel / MEDIA[2]
            original = args.kernel / f'generation_{len(plan)}.img'
            require(sha_file(image) == base['products'][MEDIA[2]]['sha256']
                    and sha_file(original) == base['disk_sha256'], 'kernel inputs changed')
            disk = work / 'load.img'
            copy_disk(original, disk)
            require(sha_file(disk) == base['disk_sha256'], 'kernel disk copy differs')
            index = binding['units'].index(SOURCE)
            target = f'unit_{index:02d}.o'
            name = '/kernel/' + target
            hashes = {'/kernel/' + key: entry['sha256'] for key, entry in base['products'].items()}
            result.update(native_id=binding['native_id'], system=binding['system'],
                          application_sdk=binding['application_sdk'], native_source_sha256=binding['native_source_sha256'],
                          disk_sha256=base['disk_sha256'], iso_sha256=sha_file(image),
                          source_sha256=binding['source_files'][SOURCE], object=base['products'][target])
            with Disk(disk, work) as fat:
                require(sha_file(fat.export(name)) == hashes[name], 'original kernel object differs')
                fat.command('remove', name)
                fat.command('sync')
            with Disk(disk, work, read_only=True) as fat:
                require(fat.info(name) is None, 'kernel object still exists on the test disk')
            result['disk_after_delete_sha256'] = sha_file(disk)
            guest, stage = start_product(image, output, disk, binding, args.cpus, 'load')
            result['measurement'] = stage
            try:
                under_load(guest, stage, target)
            finally:
                guest.close()
            verify_installed(disk, {**seed, **components['sources'], **binding['source_files'], **hashes}, work)
            result['disk_after_rebuild_sha256'] = sha_file(disk)
            verify_system_identity(args.system, binding['system'])
            require(sha_file(image) == result['iso_sha256'] and sha_file(original) == base['disk_sha256'],
                    'kernel inputs changed during the measurement')
        result['status'] = 'passed_native_kernel_load'
    except Exception as error:
        result.update(status='failed', error=str(error))
        raise
    finally:
        record(output / 'report.json', result)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('system', 'components', 'kernel', 'kit', 'nasm', 'donor-manifest', 'make-receipt', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    run(parser.parse_args())
