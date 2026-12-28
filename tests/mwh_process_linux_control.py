#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the same process ELF and glibc as a completed MWH guest under Ubuntu."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import subprocess
from tempfile import TemporaryDirectory

from mwh_linux_initramfs import newc


root = Path(__file__).resolve().parents[1]
modes = ('raw', 'glibc', 'pipe', 'stream', 'seqpacket', 'rights', 'status', 'memory', 'fault',
         'exec_child', 'exec_chain', 'exec_errors', 'exec_shared', 'spawn', 'spawn_actions',
         'spawn_errors', 'spawn_view', 'long')
kernel_sha = 'f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b'
busybox_sha = '3651ed178198a66aeae5a7eb10d41aa5525efd14659343eb53c00fa77a087ca5'
runtime_files = ('bin/true', 'lib64/ld-linux-x86-64.so.2', 'lib/x86_64-linux-gnu/libc.so.6')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def initramfs(files):
    archive = newc()
    for name in ('bin', 'lib', 'lib64', 'lib/x86_64-linux-gnu', 'proc', 'sys', 'tmp', 'dev'):
        archive.add(name, stat.S_IFDIR | 0o755)
    archive.add('dev/console', stat.S_IFCHR | 0o600, device=(5, 1))
    archive.add('dev/null', stat.S_IFCHR | 0o666, device=(1, 3))
    archive.add('bin/sh', stat.S_IFLNK | 0o777, b'busybox')
    for name, path in files.items():
        archive.add(name, stat.S_IFREG | 0o755, path.read_bytes())
    init = '''#!/bin/sh
export PATH=/bin
busybox mount -t proc proc /proc
busybox uname -a
echo LINUX_CPUS "$(busybox grep -c '^processor' /proc/cpuinfo)"
busybox sha256sum /bin/process_probe /bin/true /lib64/ld-linux-x86-64.so.2 /lib/x86_64-linux-gnu/libc.so.6
busybox sha256sum /bin/bad_image /bin/no_loader /bin/bad_loader /lib64/xx-linux-x86-64.so.2
ulimit -c 0
for mode in TEST_MODES; do
    echo LINUX_TEST "$mode"
    /bin/process_probe "$mode"
    echo LINUX_RESULT "$mode" "$?"
done
echo LINUX_TEST_DONE
busybox poweroff -f
'''
    archive.add('init', stat.S_IFREG | 0o755, init.replace('TEST_MODES', ' '.join(modes)).encode())
    return archive.bytes()


def check_log(text, cpus, hashes):
    lines = text.splitlines()
    require('5.15.0-25-generic' in text and 'x86_64 GNU/Linux' in text and
            [line for line in lines if line.startswith('LINUX_CPUS ')] == [f'LINUX_CPUS {cpus}'],
            'unexpected reference kernel or CPU count')
    for name in hashes:
        if name == 'bin/busybox':
            continue
        require([line for line in lines if line.endswith('  /' + name)] == [f'{hashes[name]}  /{name}'],
                'Linux loaded a different file: ' + name)
    expected = []
    for mode in modes:
        expected.append('LINUX_TEST ' + mode)
        if mode in ('raw', 'glibc'):
            expected.append('MWH_PROCESS_CHILD_IDENTITY')
        if mode == 'exec_child':
            expected.append('MWH_PROCESS_EXEC_NEW_CHILD')
        expected.extend(('MWH_PROCESS_' + mode.upper() + '_PASS', f'LINUX_RESULT {mode} 0'))
    expected.append('LINUX_TEST_DONE')
    events = [line for line in lines if line.startswith(('LINUX_TEST', 'LINUX_RESULT', 'MWH_PROCESS_'))]
    require(events == expected, 'incomplete, duplicated or reordered Linux results')


def check_guest(directory, guest):
    """Replay the XOS trace before accepting the corresponding Linux result."""
    from mwh_linux_process_guest import exec_inputs, modes as guest_modes, verify_case

    cpus = guest['cpus']
    require(guest['status'] == 'passed_subset' and cpus in (1, 4), 'expected a passing XOS process guest')
    negative = exec_inputs((directory / 'linux/process_probe.elf').read_bytes())
    require(guest['exec_inputs'] == {name: hashlib.sha256(data).hexdigest() for name, data in negative.items()},
            'wrong malformed inputs')
    for name, digest in guest['exec_inputs'].items():
        require(sha(directory / 'linux' / Path(name).name) == digest, 'malformed input changed: ' + name)
    for path, digest in (
            (directory / 'process_serial.log', guest['serial_sha256']),
            (directory / 'native/mwh.elf', guest['native_sha256']),
            (directory / 'linux/process_probe.elf', guest['probe_sha256']),
            (directory / 'native/build_receipt.json', guest['receipts']['native']),
            (directory / 'linux/receipt.json', guest['receipts']['probe']),
            (root / 'tests/mwh_linux_process_guest.py', guest['receipts']['runner'])):
        require(sha(path) == digest, 'XOS input or receipt changed: ' + path.name)
    serial = (directory / 'process_serial.log').read_bytes()
    require(re.findall(rb'(?m)^\[smp\] event=runtime online=(\d+) ', serial) == [str(cpus).encode()],
            'unexpected XOS CPU count')
    replies = re.split(rb'(?m)^xsh> exec-driver /bin/mwh ', serial)[1:]
    require(len(replies) == len(guest['checks']) == len(guest_modes), 'incomplete XOS case list')
    counts = re.findall(rb'(?m)^\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)\r?$', serial)
    require([list(map(int, row)) for row in counts] == [guest['baseline']] * (len(replies) + 1),
            'XOS guest did not recover to baseline')
    for mode, reply, case in zip(guest_modes, replies, guest['checks']):
        entry = '/bin/true' if mode == 'true' else '/bin/process_probe ' + mode
        require(case['status'] == 'passed' and case['after'] == guest['baseline'] and
                case['entry'] == 'exec-driver /bin/mwh ' + entry and reply.splitlines()[0] == entry.encode(),
                'missing or mismatched XOS case: ' + mode)
        observed = {}
        verify_case(mode, reply, observed)
        # JSON object member names, including the syscall numbers, are strings.
        for key, value in json.loads(json.dumps(observed)).items():
            require(case[key] == value, 'XOS trace differs from ' + mode + ' report: ' + key)
    require(any(-1 in case['parked'] for case in guest['checks']), 'missing blocking wait4(-1)')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('guest', 'inputs', 'kernel', 'busybox', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    report_path = args.guest / 'report.json'
    guest = json.loads(report_path.read_bytes())
    cpus = guest['cpus']
    check_guest(args.guest, guest)
    files = {'bin/busybox': args.busybox, 'bin/process_probe': args.guest / 'linux/process_probe.elf'}
    locked = json.loads((root / 'tests/fixtures/mwh/dynamic_inputs.json').read_bytes())['files']
    hashes = {'bin/busybox': busybox_sha, 'bin/process_probe': guest['probe_sha256'], **guest['exec_inputs']}
    for name in guest['exec_inputs']:
        files[name] = args.guest / 'linux' / Path(name).name
    for name in runtime_files:
        files[name] = args.inputs / 'rootfs' / name
        hashes[name] = locked[name]['sha256']
        require(guest['runtime']['/mwh/rootfs/' + name] == hashes[name], 'guest runtime mismatch: ' + name)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cpus': cpus, 'guest_report_sha256': sha(report_path),
              'files': hashes, 'kernel_sha256': kernel_sha, 'modes': modes,
              'runner_sha256': sha(Path(__file__)), 'writer_sha256': sha(root / 'tests/mwh_linux_initramfs.py')}

    def verify_inputs():
        require(sha(args.kernel) == kernel_sha and sha(report_path) == report['guest_report_sha256'],
                'reference kernel or XOS guest report mismatch')
        require(sha(Path(__file__)) == report['runner_sha256'] and
                sha(root / 'tests/mwh_linux_initramfs.py') == report['writer_sha256'], 'control runner changed')
        for name, path in files.items():
            require(sha(path) == hashes[name], 'reference input differs: ' + name)

    try:
        verify_inputs()
        report['qemu'] = subprocess.check_output(['qemu-system-x86_64', '--version'], text=True).splitlines()[0]
        log = out / 'serial.log'
        with TemporaryDirectory(prefix='mwh_linux_control_') as temp:
            archive = Path(temp) / 'initrd.cpio'
            archive.write_bytes(initramfs(files))
            report['initramfs_sha256'] = sha(archive)
            command = ['qemu-system-x86_64', '-machine', 'pc,accel=tcg', '-cpu', 'max',
                       '-m', '384M', '-smp', str(cpus), '-kernel', str(args.kernel), '-initrd', str(archive),
                       '-append', 'console=ttyS0 panic=-1 quiet loglevel=3 random.trust_cpu=on',
                       '-no-reboot', '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-nic', 'none']
            with log.open('wb') as stream:
                subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=240, check=True)
        verify_inputs()
        check_guest(args.guest, guest)
        check_log(log.read_text(errors='replace'), cpus, hashes)
        report['serial_sha256'] = sha(log)
        report['status'] = 'passed_subset'
    except BaseException as error:
        report['failure'] = str(error)
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS Linux same-ELF process control, {cpus} CPU, {len(modes)} cases')


if __name__ == '__main__':
    main()
