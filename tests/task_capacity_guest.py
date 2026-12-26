#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the bound native capacity supervisor on a fresh real QEMU Files disk."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'scripts'), str(ROOT / 'tests')]
from boot_smoke import Guest
from foundation_memory_guest import command_recipe, require, sha, verify_system
from make_work_disk import create_fat32
from sdk_receipt import verify_sdk
from task_smoke import pump, send_bytes
from xypm_image import Disk


def check_serial(data, build_id, descriptors, process_limit=None, thread_limit=32):
    require(re.findall(rb'\[boot\] event=kernel_enter arch=x86_64 build=([0-9a-f]+)', data)
            == [build_id.encode()], 'Missing, repeated or wrong guest build identity')
    # The boot profile deliberately demonstrates one user page fault before the
    # capacity program starts. All other faults, including a second copy, fail.
    expected = (b'[task] event=fault pid=5 vector=14 rip=0x0000000040000060 '
                b'cr2=0x0000000000100000 result=killed tid=5')
    faults = re.findall(rb'\[task\] event=fault[^\r\n]*', data)
    require(faults and faults[0] == expected and b'[task] event=created pid=5 name=probe\r\n' in data,
            'Missing intentional startup probe')
    if thread_limit == 128:
        guard = re.findall(rb'CAPACITY_PASS extended_guard_fault pid=(\d+) address=(\d+)', data)
        require(len(guard) == 1 and len(faults) == 2, 'Missing unique extended guard fault')
        pid, address = map(int, guard[0])
        actual = re.fullmatch(rb'\[task\] event=fault pid=(\d+) vector=14 rip=0x([0-9a-f]+) '
                              rb'cr2=0x([0-9a-f]+) result=killed tid=(\d+)', faults[1])
        require(actual is not None and int(actual[1]) == pid and int(actual[3], 16) == address and
                address == 0x220000000000 + 2 * 4194304 - 65536 - 8 and int(actual[4]) > 0,
                'Guard fault does not match the parent-authenticated child status')
        for marker in (b'CAPACITY_PASS extended_threads=128 tls_stack_guard join_detach_abort exact_reclaim',
                       b'CAPACITY_PASS extended_child_guard_and_cancel threads=128 exact_reclaim'):
            require(data.count(marker) == 1, 'Missing extended lifecycle evidence')
    else:
        require(faults == [expected], 'Unexpected guest fault in the legacy arena profile')
    require(data.index(expected) < data.index(b'CAPACITY_PASS '),
            'Startup probe fault occurred after capacity work began')
    for marker in (b'CAPACITY_FAIL', b'[panic]', b'BOOT_ERROR', b'event=exit_cleanup_timeout', b'kind=faulted'):
        require(marker not in data, 'Guest failure: ' + marker.decode())
    require(data.count(b'CAPACITY_ALL_PASS') == 1, 'Missing or repeated final capacity result')
    file_result = re.findall(rb'CAPACITY_PASS independent_files=(\d+) high_fd=(\d+) '
                             rb'exhaustion_reuse_cloexec_alias', data)
    require(file_result == [(b'48', str(descriptors - 1).encode())], 'FD capacity evidence differs')
    process_result = re.findall(rb'CAPACITY_PASS process_limit=(\d+) concurrent_children=(\d+) '
                                rb'overflow_atomic stale_pid_denied exact_reclaim', data)
    require(len(process_result) == 1, 'Missing process ceiling, rejection and recovery evidence')
    declared_processes, full_children = map(int, process_result[0])
    require(full_children > 12 and declared_processes > full_children,
            'Process capacity boundary was not exercised')
    if process_limit is not None:
        require(declared_processes == process_limit, 'Guest ceiling differs from the selected kernel profile')
    concurrent = re.findall(rb'CAPACITY_PASS concurrent_children=12 process_threads=' + str(thread_limit).encode() + rb' '
                            rb'global_processes=(\d+) global_threads=(\d+)', data)
    require(len(concurrent) == 1, 'Missing actual concurrent task counts')
    processes, threads = map(int, concurrent[0])
    require(processes >= 14 and threads >= thread_limit + 12, 'Selected task limits were not exercised')
    restored = re.findall(rb'CAPACITY_PASS recovered_processes=(\d+) recovered_threads=(\d+) '
                          rb'reserved=(\d+) results=(\d+)', data)
    require(len(restored) == 1 and restored[0][2:] == (b'0', b'0'),
            'Owned task objects were not recovered')
    require(b'CAPACITY_PASS process_thread_reap_reuse_and_loader' in data and
            b'[task] event=reclaimed pid=7 ' in data, 'Capacity supervisor did not finish and reclaim')
    return {'independent_files': 48, 'highest_fd': descriptors - 1,
            'process_limit': declared_processes, 'full_capacity_children': full_children,
            'process_overflow_atomic': True, 'stale_pid_denied': True, 'exact_process_reclaim': True,
            'concurrent_children': 12, 'process_threads': thread_limit,
            'high_arena_tls_stack_guard_join_detach_abort': thread_limit == 128,
            'guard_fault_and_128_thread_process_cancel_exact_reclaim': thread_limit == 128,
            'global_processes': processes, 'global_threads': threads,
            'recovered_processes': int(restored[0][0]), 'recovered_threads': int(restored[0][1]),
            'reserved_after': 0, 'thread_results_after': 0, 'expected_startup_probe_faults': 1}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, output = args.system.resolve(), args.output.resolve()
    require(output != system and not system.is_relative_to(output), 'Output overlaps the system directory')
    output.mkdir(parents=True, exist_ok=True)
    require(not any(output.iterdir()), 'Use a fresh evidence directory')
    report = {'suite': 'native_task_capacity', 'status': 'failed',
              'not_run': ['expanded_glibc_pthread_guest', 'SMP', 'long_term_stress', 'physical_hardware']}
    bindings = {}
    guest = None
    try:
        system_binding = verify_system(system)
        manifest = json.loads((system / 'manifest.json').read_text())
        supervisor = manifest.get('dynamic_terminal_probe', {})
        require(supervisor.get('scope') == 'explicit_task_capacity_supervisor_v1',
                'Build with the bound native capacity supervisor first')
        require(not manifest['capacity_probe'], 'This is the ordinary-kernel capacity profile')
        require(sha(system / 'user_supervisor.elf') == supervisor['elf_sha256'],
                'Embedded supervisor differs from its build receipt')
        sdk = verify_sdk(system / 'sdk', manifest)
        capacities = json.loads((system / 'sdk/manifest.json').read_text())['resource_capacity']
        profile = supervisor.get('thread_capacity_profile', {'mode': 1, 'limit': 32})
        require(profile in ({'mode': 1, 'limit': 32}, {'mode': 2, 'limit': 128}), 'Unknown thread capacity selection')
        thread_limit = profile['limit']
        require(capacities['processes'] >= 18 and capacities['system_threads'] >= 49 and
                capacities['thread_profile']['maximum'] == 32 and capacities['descriptors'] >= 64,
                'System budget is too small for this explicit acceptance profile')
        if thread_limit == 128:
            require(capacities.get('extended_thread_profile', {}).get('maximum') == 128 and
                    capacities['extended_thread_profile'].get('configure_mode') == 2,
                    'Extended native SDK profile differs')
        bindings.update(system=system_binding, supervisor=supervisor,
                        sdk={'tree_sha256': sdk['tree_sha256'], 'manifest_sha256': sdk['manifest_sha256']})
        report.update(build_id=manifest['build_id'], capacity_profile=capacities,
                      source_and_artifact_binding_before='passed')
        report['git_commit'] = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
        with tempfile.TemporaryDirectory(prefix='xos_task_capacity_') as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            guest = Guest(system / 'xos-install.iso', 'capacity', work_disk=disk, iso=True, log_dir=output)
            report['qemu_command_recipe'] = command_recipe(guest.command, system, disk, guest)
            executable = Path(guest.command[0]).resolve()
            bindings['qemu'] = {'executable_sha256': sha(executable)}
            (output / 'qemu_version.txt').write_text(subprocess.check_output(
                [str(executable), '--version'], text=True, timeout=10))
            guest.expect(b'xos64> ', timeout=90)
            send_bytes(guest, b'run\r')
            result = guest.expect_any((b'CAPACITY_ALL_PASS', b'CAPACITY_FAIL',
                                       b'[task] event=reclaimed pid=7 ',
                                       b'[task] event=fault pid=7 '), timeout=240)
            if result == b'CAPACITY_FAIL':
                pump(guest, 0.2)  # Preserve the complete diagnostic before closing QEMU.
            require(result == b'CAPACITY_ALL_PASS',
                    'Capacity supervisor failed before completion: ' + result.decode())
            guest.expect(b'[task] event=reclaimed pid=7 ', timeout=30)
            pump(guest, 0.2)
            report['observed'] = check_serial(bytes(guest.output), manifest['build_id'], capacities['descriptors'],
                                              capacities['processes'], thread_limit)
            require(guest.process.poll() is None, 'QEMU exited before final observation')
            guest.close()
            guest = None
            with Disk(disk, Path(temporary), True) as volume:
                for index in range(48):
                    exported = volume.export(f'/cap{index:02d}')
                    require(exported.read_bytes() == bytes([ord('A') + index % 26]),
                            'Offline distinct file bytes differ')
            report['offline_files_verified'] = 48
        require(verify_system(system) == system_binding and verify_sdk(system / 'sdk', manifest) == sdk,
                'Source, system or SDK changed during the guest run')
        report['source_and_artifact_binding_after'] = 'passed'
        report['status'] = 'passed'
        print('PASS: real process/thread expansion, 48 distinct files, FD exhaustion and cleanup')
        return 0
    except (Exception, KeyboardInterrupt) as error:
        report['error'] = str(error)
        print('FAIL: ' + str(error), file=sys.stderr)
        return 1
    finally:
        if guest is not None:
            guest.close()
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
        files = {path.relative_to(output).as_posix(): sha(path)
                 for path in sorted(output.rglob('*')) if path.is_file() and path.name != 'manifest.json'}
        (output / 'manifest.json').write_text(json.dumps(
            {'version': 1, 'files': files, 'external_bindings': bindings}, indent=2) + '\n')


if __name__ == '__main__':
    raise SystemExit(main())
