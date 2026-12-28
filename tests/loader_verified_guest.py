#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Measure single-pass verification, narrow-budget streaming and pin lifetime."""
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
from files_read_sweep_guest import pools
from make_work_disk import create_fat32
from process_smoke import command
from shell_launch_support import bind_system, sha
from task_smoke import send_bytes, pump
from toolchain import COMMON_FLAGS, X86_FLAGS, tool
from work_disk import transfer


def build_driver(sdk, source, image, out):
    digest = ','.join('0x%02x' % b for b in bytes.fromhex(sha(image)))
    (out / 'verified_input.hpp').write_text(
        'constexpr xos::execution::image_receipt expected_image{{' + digest + '},' +
        str(image.stat().st_size) + '};\n')
    # x86-64 GCC C++ ABI for xos::file::client::read_at(u32, void*, u32, u64).
    symbol = '_ZN3xos4file6client7read_atEjPvjm'
    snapshot = '_ZN3xos4file6client17read_pin_snapshotEjPvjmRNS0_19pin_snapshot_sourceE'
    binary = out / 'launcher.elf'
    build = [tool('g++'), *COMMON_FLAGS, *X86_FLAGS, '-I', str(sdk / 'include'), '-I', str(out),
             '-DXOS_READ_AT_SYMBOL="' + symbol + '"', '-DXOS_SNAPSHOT_SYMBOL="' + snapshot + '"',
             str(source), '-nostdlib', '-static', '-no-pie', '-Wl,--wrap=' + snapshot,
             '-Wl,--build-id=none,--strip-debug,--no-undefined,--fatal-warnings,-z,noexecstack,--wrap=' + symbol,
             '-T', str(sdk / 'user.ld'), str(sdk / 'crt0.o'), str(sdk / 'lib/libxos_loader.a'),
             str(sdk / 'lib/libxos.a'), '-o', str(binary)]
    with (out / 'compile.log').open('w') as log:
        subprocess.run(build, stdout=log, stderr=subprocess.STDOUT, check=True)
    return binary


def normalized(data):
    # The scheduler can insert a complete migration message between the
    # supervisor's writes of a PID, a resource count or an exit status.
    return re.sub(rb'\[sched\] event=migrate pid=\d+ from=\d+ to=\d+\r?\n', b'', data)


def sample(guest):
    data = normalized(command(guest, 'stats', b'xsh> '))
    row = re.search(rb'\[resources\] free=(\d+) tasks=(\d+) completions=(\d+)', data)
    assert row, data
    return tuple(map(int, row.groups())), pools(guest)


def run(guest, report):
    guest.expect(b'xos64> ', timeout=60)
    send_bytes(guest, b'run\r')
    guest.expect_supervisor(trace=True, timeout=60)
    command(guest, 'demo quiet', b'demo tasks')
    command(guest, 'audio stop', b'audio: service stopped')
    until = time.monotonic() + 15
    before = sample(guest)
    while before[0][1:] != (2, 0):
        assert time.monotonic() < until, before
        pump(guest, .1)
        before = sample(guest)
    report['baseline'] = before
    report['observations'] = {}
    for name, argument, expected in [('good', '/good.elf', b'VERIFIED_SINGLE_PASS accepted'),
                                     ('altered', '/altered.elf', b'VERIFIED_SINGLE_PASS denied'),
                                     ('budget', 'budget', b'VERIFIED_STREAM budget')]:
        start = len(guest.output)
        send_bytes(guest, ('exec-driver /launcher.elf ' + argument + '\r').encode())
        result = guest.expect_any((b'xsh> ', b'[panic] result=halt'), start=start, timeout=450)
        data = normalized(bytes(guest.output[start:]))
        assert result == b'xsh> ', data[-1600:]
        assert data.count(expected) == 1, data[-1600:]
        assert data.count(b'hello from file') == int(name != 'altered'), data[-1600:]
        record = re.search(rb'VERIFIED_IO digest_reads=(\d+) digest_bytes=(\d+) followup_reads=(\d+) snapshots=(\d+)', data)
        assert record, data[-1600:]
        reads, size, followup, snapshots = map(int, record.groups())
        assert size == report['image_bytes'] and reads and bool(followup) == (name == 'budget')
        assert snapshots == (reads if name != 'budget' and size >= 262144 else 0)
        report['observations'][name] = {'digest_reads': reads, 'digest_bytes': size,
                                        'followup_reads': followup, 'snapshots': snapshots}
        launcher = re.search(rb'\[loader\] started pid=(\d+) file=/launcher.elf', data)
        assert launcher and re.search(rb'\[wait\] pid=' + launcher[1] + rb' kind=exited code=0\r?\n', data), data[-1600:]
        after = sample(guest)
        assert after == before, (before, after)
        report['after_' + name] = after


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--cpus', type=int, choices=(1, 4), default=1)
    parser.add_argument('--large', action='store_true', help='span two 4096-page VM commit batches')
    args = parser.parse_args()
    system = args.system.resolve(strict=True)
    out = args.output.resolve()
    manifest = bind_system(system)
    source = root / 'tests/fixtures/file_semantics/verified_launcher.cpp'
    inputs = (Path(__file__).resolve(), source, root / 'tests/files_read_sweep_guest.py')
    out.mkdir(parents=True, exist_ok=False)
    report = {'status': 'failed', 'cpus': args.cpus, 'system_build_id': manifest['build_id'],
              'inputs': {str(p.relative_to(root)): sha(p) for p in inputs},
              'system_manifest_sha256': sha(system / 'manifest.json'),
              'sdk_manifest_sha256': sha(system / 'sdk/manifest.json'), 'iso_sha256': sha(system / 'xos-install.iso')}
    try:
        with TemporaryDirectory(dir=out) as temporary:
            disk = Path(temporary) / 'work.img'
            create_fat32(disk, 512)
            image = Path(temporary) / 'input.elf'
            # The last byte lies outside every LOAD. Both files would execute
            # identically if receipt checking stopped at the mapped extent.
            original = system / 'user_hello.image.elf'
            extended_size = (16 * 1024 * 1024 if args.large else 128 * 1024) + 3
            if (original.stat().st_size >= extended_size or
                    sha(original) != manifest['artifacts'][original.name]['sha256']):
                raise ValueError('expected a bound hello image smaller than the test payload')
            image.write_bytes(original.read_bytes())
            with image.open('ab') as stream:
                stream.truncate(extended_size)
            driver = build_driver(system / 'sdk', source, image, out)
            report.update(launcher_sha256=sha(driver), good_sha256=sha(image), image_bytes=image.stat().st_size)
            transfer(disk, 'import', '/launcher.elf', driver)
            transfer(disk, 'import', '/good.elf', image)
            with image.open('r+b') as stream:
                stream.seek(-1, 2)
                stream.write(b'\x01')
            report['altered_sha256'] = sha(image)
            transfer(disk, 'import', '/altered.elf', image)
            report['disk_sha256'] = sha(disk)
            guest = Guest(system / 'xos-install.iso', 'verified', work_disk=disk, cpus=args.cpus, log_dir=out)
            try:
                report['qemu'] = subprocess.check_output([guest.command[0], '--version'], text=True).splitlines()[0]
                run(guest, report)
            finally:
                guest.close()
                report['serial_sha256'] = sha(out / 'verified_serial.log')
        if bind_system(system) != manifest or report['inputs'] != {
                str(p.relative_to(root)): sha(p) for p in inputs} or sha(driver) != report['launcher_sha256']:
            raise ValueError('guest inputs changed during qualification')
        report['status'] = 'passed'
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS ordinary launcher, one full read, altered trailer denied, budget fallback, resources recovered', args.cpus)


if __name__ == '__main__':
    main()
