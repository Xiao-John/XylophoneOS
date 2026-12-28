#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Build the AArch64 El Torito image and its native, single-disk UEFI installer."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import zlib

import build_aarch64 as arm
from make_iso import SECTOR, BOOT_RBA, BOOT_CATALOG_RBA, both16, both32, record
from make_work_disk import create_fat32, make_image
from work_disk import transfer

ROOT = arm.ROOT
MIB = 1 << 20
WORK_LBA = MIB // 512
ESP_LBA = WORK_LBA + 512 * MIB // 512
INSTALL_BYTES = 548 * MIB
SETUP = 'src/boot/uefi/aarch64_setup.cpp'


def require(value, message):
    if not value:
        raise ValueError(message)


def checked_system(folder, version, clang):
    manifest = json.loads((folder / 'manifest.json').read_bytes())
    fields = ('arch', 'platform', 'firmware', 'stage', 'trusted_virtio', 'tools', 'sources')
    identity = {key: manifest[key] for key in fields}
    expected = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()[:16]
    require([identity[k] for k in fields[:5]] == ['aarch64', 'virt', 'uefi', 'native', True] and
            manifest['trusted_virtio'] is True and manifest['version'] == version and
            manifest['build_id'] == expected, 'expected matching AArch64 virt work build')
    require(identity['sources'] == arm.input_hashes(clang), 'rebuild the native system from current sources')
    for name in (arm.ESP_NAME, 'BOOTAA64.EFI', 'kernel.elf', 'user_hello.elf', 'sdk/manifest.json'):
        source = folder / name
        require(not source.is_symlink() and source.is_file() and manifest['artifacts'][name] ==
                {'sha256': arm.sha256(source), 'bytes': source.stat().st_size}, 'unexpected input: ' + name)
    require(arm.verify_sdk(folder / 'sdk')['build_id'] == expected, 'wrong SDK')
    return manifest


def prefix(data, lba):
    size = ((len(data.rstrip(b'\0')) + 511) // 512) * 512
    result = bytearray(data[:size])
    for sector in (0, 6):
        offset = sector * 512
        require(result[offset+510:offset+512] == b'\x55\xaa', 'bad FAT32 signature')
        struct.pack_into('<I', result, offset + 28, lba)
    return result


def payload(folder, temp, version):
    # FatFs picks the first FAT partition in the MBR. Keep the EFI files on a
    # separate partition and leave the work volume first for the native service.
    esp = temp / 'disk.img'
    arm.build_fat32_esp_image(esp, {('EFI', 'BOOT', 'BOOTAA64.EFI'): (folder / 'BOOTAA64.EFI').read_bytes(),
                                    ('KERNEL.ELF',): (folder / 'kernel.elf').read_bytes()})
    require(arm.sha256(esp) == arm.sha256(folder / arm.ESP_NAME) and esp.stat().st_size == 36 * MIB,
            'ESP does not match the system')
    system = prefix(esp.read_bytes()[MIB:], ESP_LBA)
    volume = temp / 'work.img'
    create_fat32(volume, 512)
    welcome = temp / 'welcome.txt'
    welcome.write_text(f'XylophoneOS {version} for AArch64\n'
                       'Try help, ls /, exec-file hello.elf and sync in Xsh.\n')
    transfer(volume, 'import', '/hello.elf', folder / 'user_hello.elf')
    transfer(volume, 'import', '/welcome.txt', welcome)
    # The host formatter writes both FATs and allocates new files consecutively.
    with volume.open('rb') as stream:
        region = stream.read(4 * MIB)
        while block := stream.read(MIB):
            require(block == bytes(MIB), 'work data beyond the installation prefix')
    work = prefix(region, WORK_LBA)
    mbr = bytearray(512)
    for i, (kind, start, length) in enumerate(((0x0c, WORK_LBA, 512), (0xef, ESP_LBA, 35))):
        struct.pack_into('<B3sB3sII', mbr, 446 + i * 16, 0, b'\xfe\xff\xff', kind,
                         b'\xfe\xff\xff', start, length * MIB // 512)
    mbr[510:] = b'\x55\xaa'
    data = bytes(mbr + work + system)
    layout = dict(install_bytes=INSTALL_BYTES, payload_bytes=len(data), payload_crc=zlib.crc32(data),
                  work_lba=WORK_LBA, work_bytes=len(work), esp_lba=ESP_LBA, esp_bytes=len(system))
    return layout, data


def installer(temp, clang, version, layout, data):
    (temp / 'setup_layout.hpp').write_text(
        f'#define XOS_SETUP_VERSION "{version}"\n' +
        ''.join(f'inline constexpr xos::u64 {key} = {value}ull;\n' for key, value in layout.items()))
    (temp / 'setup.bin').write_bytes(data)
    (temp / 'payload.S').write_text('.section .rodata,"a"\n.global setup_data\n'
                                    '.hidden setup_data\nsetup_data:\n.incbin "setup.bin"\n')
    subprocess.run([clang, *arm.TARGET, *arm.COMMON, '-fPIC', '-fvisibility=hidden', '-fshort-wchar',
                    '-I', temp, '-c', SETUP, '-o', temp / 'setup.o'], cwd=ROOT, check=True)
    subprocess.run([clang, *arm.TARGET, '-c', 'payload.S', '-o', 'payload.o'], cwd=temp, check=True)
    subprocess.run([*arm.linker(), *arm.LINK, '-shared', '-Bsymbolic', '--apply-dynamic-relocs',
                    '-T', ROOT / arm.LOADER_LINK, 'setup.o', 'payload.o', '-o', 'setup.elf'],
                   cwd=temp, check=True)
    program = temp / 'BOOTAA64.EFI'
    arm.convert_elf_to_efi(temp / 'setup.elf', program)
    boot = temp / 'optical.img'
    boot.write_bytes(make_image())
    transfer(boot, 'mkdir', '/EFI')
    transfer(boot, 'mkdir', '/EFI/BOOT')
    transfer(boot, 'import', '/EFI/BOOT/BOOTAA64.EFI', program)
    transfer(boot, 'export', '/EFI/BOOT/BOOTAA64.EFI', temp / 'check.efi')
    require(arm.sha256(program) == arm.sha256(temp / 'check.efi'), 'installer readback failed')
    return boot.read_bytes()


def optical_image(boot):
    require(0 < len(boot) <= 65535 * 512 and not len(boot) % SECTOR, 'invalid EFI boot extent')
    total = BOOT_RBA + len(boot) // SECTOR
    root, table = 19, 20
    image = bytearray(total * SECTOR)

    def sector(n):
        return memoryview(image)[n * SECTOR:(n + 1) * SECTOR]

    pvd = sector(16)
    pvd[:7] = b'\x01CD001\x01'
    pvd[8:40] = b'XOS'.ljust(32)
    pvd[40:72] = b'XOS_AARCH64'.ljust(32)
    pvd[80:88] = both32(total)
    pvd[120:132] = both16(1) + both16(1) + both16(SECTOR)
    pvd[132:140] = both32(10)
    struct.pack_into('<I', pvd, 140, table)
    struct.pack_into('>I', pvd, 148, table + 1)
    dot = record(root, SECTOR, 2, b'\0')
    pvd[156:190] = dot
    pvd[881] = 1
    desc = sector(17)
    desc[:7] = b'\0CD001\x01'
    desc[7:39] = b'EL TORITO SPECIFICATION'.ljust(32, b'\0')
    struct.pack_into('<I', desc, 71, BOOT_CATALOG_RBA)
    sector(18)[:7] = b'\xffCD001\x01'
    entries = (dot + record(root, SECTOR, 2, b'\x01') +
               record(BOOT_RBA, len(boot), 0, b'EFIBOOT.IMG;1'))
    sector(root)[:len(entries)] = entries
    for i, order in enumerate(('<', '>')):
        struct.pack_into(order + 'BBIHBB', sector(table + i), 0, 1, 0, root, 1, 0, 0)
    catalog = sector(BOOT_CATALOG_RBA)
    catalog[:2] = b'\x01\xef'
    catalog[4:28] = b'XOS AARCH64'.ljust(24)
    catalog[30:32] = b'\x55\xaa'
    struct.pack_into('<H', catalog, 28, -sum(struct.unpack_from('<16H', catalog)) & 0xffff)
    catalog[32] = 0x88
    struct.pack_into('<HI', catalog, 38, len(boot) // 512, BOOT_RBA)
    image[BOOT_RBA * SECTOR:] = boot
    return image


def build(folder, output):
    version = arm.read_release_version(ROOT / 'VERSION')
    clang = arm.find_clang()
    manifest = checked_system(folder, version, clang)
    output.parent.mkdir(parents=True, exist_ok=True)
    require(output.suffix == '.iso' and not output.exists() and not output.with_suffix('.json').exists(),
            'choose a new .iso output and receipt')
    with TemporaryDirectory(dir=output.parent) as tmp:
        temp = Path(tmp).resolve()
        layout, data = payload(folder, temp, version)
        boot = installer(temp, clang, version, layout, data)
        image = optical_image(boot)
        index = image.find(data)
        require(index >= BOOT_RBA * SECTOR and image.count(data) == 1, 'missing optical payload')
        record = dict(version=version, arch='aarch64', platform='virt', firmware='uefi',
                      build=manifest['build_id'], layout=layout, payload_offset=index,
                      payload_sha256=hashlib.sha256(data).hexdigest(),
                      iso_bytes=len(image), iso_sha256=hashlib.sha256(image).hexdigest(),
                      kernel_sha256=manifest['artifacts']['kernel.elf']['sha256'],
                      sdk_sha256=manifest['artifacts']['sdk/manifest.json']['sha256'],
                      installer_sha256=arm.sha256(temp / 'BOOTAA64.EFI'))
        with output.open('xb') as stream:
            stream.write(image)
        with output.with_suffix('.json').open('x') as stream:
            stream.write(json.dumps(record, indent=2, sort_keys=True) + '\n')
        print('AArch64 UEFI', version, record['build'], record['iso_sha256'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--system', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    build(args.system.resolve(), args.output.absolute())
