#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Install from a UEFI SCSI CD, remove it and test persistent Xsh on two cold boots."""

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from build_aarch64_iso import MIB, require
from build_aarch64 import sha256
from run_aarch64 import MACHINE, find_firmware


@contextmanager
def guest(log, qemu, firmware, iso, disk, mode, other=None):
    cmd = [qemu, '-machine', MACHINE, '-cpu', 'cortex-a57', '-accel', 'tcg', '-smp', '1',
           '-m', '512M', '-bios', str(firmware), '-nic', 'none', '-display', 'none',
           '-monitor', 'none', '-serial', 'stdio', '-no-reboot']
    if iso:
        cmd += ['-device', 'virtio-scsi-pci,id=scsi,addr=1',
                '-drive', 'file=' + str(iso).replace(',', ',,') + ',format=raw,media=cdrom,readonly=on,if=none,id=cd',
                '-device', 'scsi-cd,drive=cd,bus=scsi.0,bootindex=1']
    for index, target in enumerate((disk, other)):
        if not target:
            continue
        slot = 3 if mode == 'wrong_slot' else 2 + index
        cmd += ['-drive', 'file=' + str(target).replace(',', ',,') + f',format=raw,if=none,id=d{index}',
                '-device', f'virtio-blk-pci,drive=d{index},disable-legacy=on,addr={slot},bootindex={index+2}']
    data = bytearray()
    pos = 0
    with log.open('xb') as output, subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                                   stderr=subprocess.STDOUT) as process:
        def expect(text, send=''):
            nonlocal pos
            if send:
                process.stdin.write(send.encode())
                process.stdin.flush()
            deadline = time.monotonic() + 75
            while text.encode() not in data[pos:]:
                require(time.monotonic() < deadline, f'timeout: {text} {data[-360:]!r}')
                if select.select([process.stdout], [], [], .2)[0]:
                    chunk = os.read(process.stdout.fileno(), 8192)
                    require(chunk, f'guest exited: {data[-360:]!r}')
                    output.write(chunk)
                    output.flush()
                    data.extend(chunk)
                    require(b'[panic]' not in data, 'guest panic')
            pos = data.index(text.encode(), pos) + len(text)
        try:
            yield expect, process
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()


def verify_disk(disk, iso, meta):
    layout = meta['layout']
    start = meta['payload_offset']
    data = iso.read_bytes()[start:start + layout['payload_bytes']]
    require(hashlib.sha256(data).hexdigest() == meta['payload_sha256'], 'unexpected payload')
    split = 512 + layout['work_bytes']
    with disk.open('rb') as stream:
        for pos, content in ((0, data[:512]), (512 * layout['work_lba'], data[512:split]),
                             (512 * layout['esp_lba'], data[split:]), (disk.stat().st_size, b'')):
            require(stream.tell() <= pos, 'overlapping disk extents')
            while stream.tell() < pos:
                length = min(MIB, pos - stream.tell())
                require(stream.read(length) == bytes(length), 'unexpected disk write')
            require(stream.read(len(content)) == content, 'installed data differs')


def exercise(iso, output):
    meta = json.loads(iso.with_suffix('.json').read_bytes())
    require(sha256(iso) == meta['iso_sha256'] and meta['arch'] == 'aarch64', 'unexpected ISO')
    qemu = shutil.which(os.environ.get('QEMU_AARCH64', 'qemu-system-aarch64'))
    require(qemu, 'missing qemu-system-aarch64')
    firmware = find_firmware(qemu)
    report = dict(version=meta['version'], build=meta['build'], iso_sha256=meta['iso_sha256'],
                  qemu=subprocess.check_output([qemu, '--version'], text=True).splitlines()[0],
                  firmware_sha256=sha256(firmware), machine=MACHINE, checks=[])
    output.mkdir(parents=True)
    for mode in ('install', 'no_disk', 'multiple', 'wrong_slot', 'small', 'occupied',
                 'cancel_first', 'cancel_second', 'damaged'):
        with TemporaryDirectory(dir=output) as directory:
            temp = Path(directory)
            disk = temp / 'blank.img' if mode != 'no_disk' else None
            extra = temp / 'extra.img' if mode == 'multiple' else None
            medium = iso
            for target in (disk, extra):
                if target:
                    with target.open('xb') as stream:
                        stream.truncate((128 if mode == 'small' else 1024) * MIB)
            if mode == 'occupied':
                with disk.open('r+b') as stream:
                    stream.seek(meta['layout']['install_bytes'] - 1)
                    stream.write(b'X')
            if mode == 'damaged':
                medium = temp / 'corrupt.iso'
                bad = bytearray(iso.read_bytes())
                bad[meta['payload_offset'] + 512] ^= 1
                medium.write_bytes(bad)
            before = {p: sha256(p) for p in (disk, extra) if p and mode != 'install'}
            with guest(output / (mode + '.log'), qemu, firmware, medium, disk, mode, extra) as (wait, vm):
                wait('XylophoneOS ' + meta['version'] + '    AArch64 UEFI Setup')
                if mode in ('no_disk', 'multiple', 'wrong_slot'):
                    wait('Connect one modern Virtio disk')
                elif mode == 'small':
                    wait('Disk too small')
                else:
                    wait('Check blank disk')
                    if mode == 'cancel_first':
                        wait('Cancelled. Disk unchanged.', '\x1b')
                    elif mode == 'occupied':
                        wait('Disk contains data', '\r')
                    else:
                        wait('Install XOS on Disk 0', '\r')
                        if mode == 'cancel_second':
                            wait('Cancelled. Disk unchanged.', '\x1b')
                        elif mode == 'damaged':
                            wait('Media checksum failed.', '\r')
                        else:
                            wait('Installation complete.', '\r')
                            vm.stdin.write(b'\r')
                            vm.stdin.flush()
                            require(vm.wait(timeout=15) == 0, 'firmware reset failed')
            for target, digest in before.items():
                require(sha256(target) == digest, 'failed setup changed a disk')
            if mode == 'install':
                verify_disk(disk, iso, meta)
                for phase in ('cold', 'reboot'):
                    with guest(output / (phase + '.log'), qemu, firmware, None, disk, phase) as (wait, _):
                        wait('arch=aarch64 build=' + meta['build'])
                        wait('XylophoneOS ' + meta['version'])
                        wait('xsh> ')
                        wait('XylophoneOS ' + meta['version'] + ' for AArch64', 'cat /welcome.txt\r')
                        wait('xsh> ')
                        wait('hello from file', 'exec-file hello.elf\r')
                        wait('xsh> ')
                        if phase == 'cold':
                            wait(' (new)', 'edit /proof.txt\r')
                            wait('xsh> ', 'native-arm-work\r:wq\r')
                        else:
                            wait('native-arm-work', 'cat /proof.txt\r')
                            wait('xsh> ')
                        wait('[files] sync=ok', 'sync\r')
            report['checks'].append(mode)
            print('PASS', mode, flush=True)
    require(sha256(iso) == meta['iso_sha256'], 'input changed')
    report.update(cold_boot_without_cd=True, cold_file_readback=True, installed_bytes_verified=True)
    (output / 'result.json').write_text(json.dumps(report, indent=2, sort_keys=True) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    exercise(args.iso.resolve(strict=True), args.output.absolute())
