#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run locked Ubuntu dynamic programs through MWH in a source-bound XOS guest."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(root / 'scripts'), str(root / 'tests')]
from boot_smoke import Guest
from build_mwh import build
from make_work_disk import create_fat32
from process_smoke import command, resources
from process_wait_any_guest import system_identity, verify_system_identity
from task_smoke import pump
from work_disk import transfer


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--inputs', type=Path, required=True, help='directory containing rootfs/')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    inputs = args.inputs.resolve(strict=True)
    out = args.output.absolute()
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cpus': args.cpus, 'cases': [],
              'scope': 'single_thread_dynamic_linux_private_read_only_rootfs',
              'not_run': ['wechat', 'threads', 'signals', 'fork_exec', 'desktop', 'network']}
    guest = None
    try:
        identity = system_identity(system)
        report.update(identity)
        report['source_commit'] = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip()
        report['qemu_version'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        lock_path = root / 'tests/fixtures/mwh/dynamic_inputs.json'
        lock = json.loads(lock_path.read_text())
        report['input_lock_sha256'] = sha(lock_path)
        for name, entry in lock['files'].items():
            path = inputs / 'rootfs' / name
            assert path.stat().st_size == entry['bytes'] and sha(path) == entry['sha256'], name
        report['inputs'] = lock['files']
        binary = build(system, out / 'native')
        report['native_build'] = json.loads((out / 'native/build_receipt.json').read_text())
        fixture = root / 'tests/fixtures/mwh/dynamic_vm.S'
        report['vm_fixture_sha256'] = sha(fixture)
        subprocess.run(['x86_64-elf-as', '--64', str(fixture), '-o', str(out / 'dynamic_vm.o')], check=True)
        subprocess.run(['x86_64-elf-ld', '-pie', '--dynamic-linker', '/lib64/ld-linux-x86-64.so.2',
                        '-z', 'noexecstack', str(out / 'dynamic_vm.o'), '-o', str(out / 'dynamic_vm.elf')], check=True)
        report['vm_elf_sha256'] = sha(out / 'dynamic_vm.elf')
        with tempfile.TemporaryDirectory(prefix='mwh_dynamic_disk_') as directory:
            disk = Path(directory) / 'work.img'
            create_fat32(disk, 512)
            for name in ['/bin', '/mwh', '/mwh/rootfs', '/mwh/rootfs/bin', '/mwh/rootfs/lib',
                         '/mwh/rootfs/lib/x86_64-linux-gnu', '/mwh/rootfs/lib64']:
                transfer(disk, 'mkdir', name)
            transfer(disk, 'import', '/bin/mwh', binary)
            for name in lock['files']:
                transfer(disk, 'import', '/mwh/rootfs/' + name, inputs / 'rootfs' / name)
            transfer(disk, 'import', '/mwh/rootfs/bin/dynamic_vm', out / 'dynamic_vm.elf')
            malformed = out / 'malformed.elf'
            data = bytearray((inputs / 'rootfs/bin/true').read_bytes())
            data[0] = 0
            malformed.write_bytes(data)
            transfer(disk, 'import', '/mwh/rootfs/bin/malformed', malformed)
            guest = Guest(system / 'xos-install.iso', 'runtime', work_disk=disk, log_dir=out, cpus=args.cpus)
            guest.expect(b'xos64> ', timeout=45)
            command(guest, 'run', b'xsh> ')
            assert f'[smp] event=runtime online={args.cpus}'.encode() in guest.output
            for pid in range(1, 7):
                command(guest, 'kill ' + str(pid), b'xsh> ')
            command(guest, 'trace on', b'xsh> ')
            baseline = resources(guest)
            report['baseline'] = baseline
            cases = [('/bin/true', 0, None), ('/bin/dynamic_vm', 0, b'MWH_DYNAMIC_VM_PASS\n'), ('/bin/echo MWH_DYNAMIC_ECHO_OK', 0, b'MWH_DYNAMIC_ECHO_OK\r?\n'),
                     ('/bin/malformed', 125, b'MWH_LOAD_FAILED'), ('/bin/missing', 125, b'MWH_LOAD_FAILED'),
                     ('/../bin/true', 125, b'MWH_LOAD_FAILED'), ('/bin/true', 0, None)]
            for arguments, code, marker in cases:
                reply = command(guest, 'exec-driver /bin/mwh ' + arguments, b'xsh> ', timeout=90)
                status_reply = re.sub(rb'\[task\] event=reclaimed pid=\d+ pages=\d+\r?\n', b'', reply)
                assert f'kind=exited code={code}'.encode() in status_reply, reply[-8000:]
                if marker:
                    assert re.search(marker, reply), reply[-8000:]
                if code == 0:
                    assert b'MWH_TARGET_CODE 0' in status_reply and b'MWH_TARGET_OUTCOME 1' in status_reply, reply[-8000:]
                for _ in range(30):
                    after = resources(guest)
                    if after == baseline:
                        break
                    pump(guest, 0.1)
                assert after == baseline, (baseline, after)
                report['cases'].append({'arguments': arguments, 'exit': code, 'status': 'passed', 'after': after})
                print('PASS', arguments, flush=True)
            verify_system_identity(system, identity)
            for name, entry in lock['files'].items():
                assert sha(inputs / 'rootfs' / name) == entry['sha256']
            assert sha(lock_path) == report['input_lock_sha256']
            assert sha(fixture) == report['vm_fixture_sha256']
            report['status'] = 'passed_subset'
    except Exception as error:
        report['error'] = str(error)
        raise
    finally:
        if guest:
            (out / 'serial.txt').write_bytes(guest.output)
            guest.close()
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
