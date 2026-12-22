#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise matching 512-FD native and glibc SDKs against real Files/FatFs."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'scripts')]
from boot_smoke import Guest
from foundation_memory_guest import command_recipe, verify_system, no_guest_faults, sha
from foundation_boot_guest import write_evidence
from make_work_disk import create_fat32
from process_smoke import command, resources
from sdk_receipt import verify_sdk
from shell_launch_support import check_result
from task_smoke import send_bytes, pump
from work_disk import transfer


def glibc_binding(directory):
    path = directory / 'manifest.json'
    metadata = json.loads(path.read_text())
    if metadata.get('status') != 'static_sdk_built':
        raise ValueError('a completed matching static glibc SDK is required')
    policy = metadata['resource_capacity']
    if policy['descriptors'] != 512 or policy['file_objects_system'] != 512:
        raise ValueError('glibc SDK must use the explicit 512 FD/inode profile')
    for name, digest in metadata['inputs'].items():
        if sha(ROOT / name) != digest:
            raise ValueError('glibc SDK source differs: ' + name)
    for name, digest in metadata['artifacts'].items():
        if sha(directory / 'sysroot' / name) != digest:
            raise ValueError('glibc SDK artifact differs: ' + name)
    return {'manifest_sha256': sha(path), 'artifacts': metadata['artifacts'],
            'source_sha256': metadata['source_sha256'], 'resource_capacity': policy}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--glibc-sdk', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    system, gnu = args.system.resolve(), args.glibc_sdk.resolve()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'scope': 'native and static glibc 512-FD profile',
              'checks': [], 'not_run': ['dynamic_glibc', 'smp', 'hardware', 'long_term_stress']}
    bindings = {}
    guest = None
    fixture = ROOT / 'tests/fixtures/file_semantics/descriptor_guest.c'
    try:
        bindings['system'] = verify_system(system)
        system_manifest = json.loads((system / 'manifest.json').read_text())
        sdk = system / 'sdk'
        bindings['native_sdk'] = verify_sdk(sdk, system_manifest)
        policy = json.loads((sdk / 'manifest.json').read_text())['resource_capacity']
        if policy['descriptors'] != 512 or policy['file_objects_system'] != 512:
            raise ValueError('system/native SDK must use the explicit 512 profile')
        bindings['glibc_sdk'] = glibc_binding(gnu)
        bindings['sources'] = {str(p.relative_to(ROOT)): sha(p) for p in (fixture, Path(__file__))}
        compiler = shutil.which('x86_64-elf-gcc')
        if not compiler:
            raise ValueError('cross compiler missing')
        bindings['compiler_sha256'] = sha(Path(compiler))
        libgcc = Path(subprocess.check_output([compiler, '-print-libgcc-file-name'], text=True).strip())
        bindings['libgcc_sha256'] = sha(libgcc)
        native, glibc = output / 'native.elf', output / 'glibc.elf'
        native_command = [compiler, '-O2', '-std=c11', '-mno-red-zone', '-fno-pie', '-fno-pic',
                          '-fno-stack-protector', '-ftls-model=local-exec', '-idirafter', str(sdk / 'include'),
                          '-nostdlib', '-static', '-no-pie',
                          '-Wl,--build-id=none,--no-undefined,-z,noexecstack,-z,max-page-size=4096',
                          '-T', str(sdk / 'user.ld'), str(sdk / 'crt0_posix.o'), str(fixture),
                          '-Wl,--start-group', str(sdk / 'lib/libxos.a'), str(sdk / 'lib/libxos_loader.a'),
                          str(sdk / 'lib/libc.a'), str(sdk / 'lib/libm.a'), str(libgcc),
                          '-Wl,--end-group', '-o', str(native)]
        glibc_command = [sys.executable, str(ROOT / 'scripts/build_glibc_program.py'),
                         '--sdk', str(gnu / 'sysroot'), '--source', str(fixture), '--output', str(glibc)]
        report['build_commands'] = [native_command, glibc_command]
        with (output / 'compile.log').open('w') as log:
            for argv in report['build_commands']:
                subprocess.run(argv, stdout=log, stderr=subprocess.STDOUT, check=True)
        bindings['programs'] = {p.name: sha(p) for p in (native, glibc)}
        report['build_id'] = system_manifest['build_id']
        report['source_commit'] = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
        with tempfile.TemporaryDirectory(prefix='f08_fd_') as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            for binary in (native, glibc):
                transfer(disk, 'import', '/' + binary.name, binary)
            guest = Guest(system / 'xos-install.iso', 'fd512', iso=True, work_disk=disk, log_dir=output)
            report['qemu_command_recipe'] = command_recipe(guest.command, system, disk, guest)
            bindings['qemu_sha256'] = sha(Path(guest.command[0]).resolve())
            guest.expect(b'xos64> ', timeout=90)
            send_bytes(guest, b'run\r')
            guest.expect_supervisor(trace=True, timeout=90)
            pump(guest, 1)
            report['initial_resources'] = resources(guest)
            for family in ('native', 'glibc'):
                baseline = None
                for iteration in range(2):
                    result = command(guest, f'exec-file /{family}.elf', b'kind=', timeout=300)
                    marker = (f'FD_PROFILE_PASS family={family} distinct=508 high_fd=511 query=512 '
                              'exhaustion_atomic alias_cloexec reclaim_reuse').encode()
                    check_result(result, 0, (marker,))
                    current = resources(guest)
                    if baseline is not None and current != baseline:
                        raise ValueError('repeated capacity run leaked resources: ' + family)
                    baseline = current
                    report['checks'].append({'family': family, 'iteration': iteration + 1,
                                             'distinct_files': 508, 'high_fd': 511,
                                             'status': 'passed', 'resources_after': current})
            no_guest_faults(bytes(guest.output))
            guest.close()
            (output / 'guest.serial.log').write_bytes(guest.output)
            guest = None
            for prefix in ('nfd', 'gfd'):
                for index in (0, 255, 507):
                    target = output / f'{prefix}{index:03d}.bin'
                    transfer(disk, 'export', f'/{prefix}{index:03d}', target)
                    if target.read_bytes() != bytes([ord('A') + index % 26]):
                        raise ValueError('offline file contents differ')
            report['offline_samples'] = 6
        if verify_system(system) != bindings['system'] or verify_sdk(sdk, system_manifest) != bindings['native_sdk']:
            raise ValueError('system/native SDK changed during execution')
        if glibc_binding(gnu) != bindings['glibc_sdk']:
            raise ValueError('glibc SDK changed during execution')
        if bindings['sources'] != {str(p.relative_to(ROOT)): sha(p) for p in (fixture, Path(__file__))}:
            raise ValueError('fixture inputs changed during execution')
        report['source_and_artifact_binding_before_and_after'] = 'passed'
        report['status'] = 'passed'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        if guest:
            guest.close()
            (output / 'failed.serial.log').write_bytes(guest.output)
        write_evidence(output, report, bindings)
    print('PASS native/glibc 512 FD profile, 508 distinct files, FD511, queries and recovery')


if __name__ == '__main__':
    main()
