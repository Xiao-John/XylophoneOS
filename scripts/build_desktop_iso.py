#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Assemble an El Torito installer with two PC boot profiles and one offline desktop."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import zlib

import make_boot_disk
import make_iso
from release_version import read_release_version
from stage_glibc_daily_runtime import loaded_image
from xypm_format import canonical, load_json, require, sha_file
from xypm_image import Disk, load_db, transact, validate_dependencies, verify_files

root = Path(__file__).resolve().parents[1]
chunk = 32768
volume_bytes = 512 << 20
setup_bytes = 8192


def desktop_volume(args, temp):
    source = args.desktop / 'installed.img'
    report = load_json(args.desktop / 'report.json')
    profile = load_json(args.profile)
    dash = load_json(args.dash)
    manager = load_json(args.stock / 'build_receipt.json')
    require(source.stat().st_size == volume_bytes and sha_file(source) == report['disk_sha256']
            and report['action'] == 'install' and report['source_disk_sha256'] is None
            and report['profile_sha256'] == manager['profile_sha256'] == sha_file(args.profile)
            and report['sdk_manifest_sha256'] == manager['sdk_manifest_sha256'] == dash['sdk_manifest_sha256']
            and set(report['packages']) == {'xos.mobius', 'xos.notes', 'friends.qt_demo'},
            'system, desktop and stock inputs must share the same SDK and profile')
    disk = temp / 'volume.img'
    daily = args.stock / 'daily.xpk'
    daily_digest = sha_file(daily)
    transact(source, disk, profile, 'install', package=daily, expected_sha256=daily_digest,
             require_initialized=True)
    tools = {'dash': (root / dash['elf'], dash['sha256']),
             'xypm': (args.stock / 'xypm.elf', manager['output_sha256'])}
    with Disk(disk, temp) as fs:
        for name, (path, digest) in tools.items():
            dest = '/usr/bin/' + name
            require(not fs.info(dest) and sha_file(path) == digest, 'wrong stock ELF or path collision')
            public = temp / (name + '.elf')
            subprocess.run(['x86_64-elf-objcopy', '--strip-debug', path, public], check=True)
            require(sha_file(path) == digest and loaded_image(path.read_bytes()) == loaded_image(public.read_bytes()),
                    'debug stripping changed the loadable image')
            tools[name] = public, sha_file(public)
            fs.command('import', dest, public)
        fs.command('sync')
        db = load_db(fs, profile, require_initialized=True)
        validate_dependencies(db)
        count = verify_files(fs, db)
        packages = {k: v['sha256'] for k, v in db['packages'].items()}
        require(len(packages) == 4 and daily_digest in packages.values()
                and report['packages'].items() <= packages.items(), 'desktop package set changed')
        elfs = {**report['elfs'], **{'/usr/bin/' + k: v[1] for k, v in tools.items()}}
        for path, digest in elfs.items():
            require(sha_file(fs.export(path)) == digest, 'installed file changed: ' + path)
    return disk, {'packages': packages, 'files': count, 'programs': elfs,
                  'profile_sha256': report['profile_sha256'], 'sdk_sha256': report['sdk_manifest_sha256']}


def boot_prefix(system, backend, temp, version):
    manifest = load_json(system / 'manifest.json')
    expected = ('virtio_blk_modern', 49) if backend == 'virtio' else ('ata_primary_master', 0)
    storage = manifest['storage_backend']
    require(manifest.get('desktop_boot') is True and manifest['version'] == version
            and (storage['backend'], storage['pci_instance']) == expected, 'wrong desktop system profile')
    disk = temp / (backend + '.img')
    result = make_boot_disk.build(system, disk, data_mib=512)
    offset = result['data_partition']['offset']
    require(offset % chunk == 0 and sha_file(system / 'manifest.json') == result['system_manifest_sha256'],
            'inconsistent boot profile')
    with disk.open('rb') as stream:
        data = stream.read(offset)
    require(len(data) == offset and data[510:512] == b'\x55\xaa', 'short boot prefix')
    return data, result['system_build_id']


def assemble(args, temp, version):
    disk, record = desktop_volume(args, temp)
    virtio, v_id = boot_prefix(args.virtio, 'virtio', temp, version)
    ata, a_id = boot_prefix(args.ata, 'ata', temp, version)
    require(len(virtio) == len(ata), 'boot profiles need the same partition offset')
    offset = len(virtio)
    # The omitted FAT32 tail is checked for zeroes by the installer before copying.
    with disk.open('r+b') as source:
        for sector in (0, 6):
            source.seek(sector * 512 + 28)
            source.write(struct.pack('<I', offset // 512))
        source.seek(0)
        length = 0
        while block := source.read(chunk):
            if block != bytes(chunk):
                length = source.tell()
        source.seek(0)
        volume = source.read(length)
    require(length % chunk == 0 and length > 0 and len(volume) == length, 'invalid FAT32 geometry')
    record.update(version=version, partition_offset=offset, installed_bytes=offset + volume_bytes,
                  volume_bytes=length, builds={'virtio': v_id, 'ata': a_id})
    # make_iso lays the files immediately after the boot extent, root and two path tables.
    start = make_iso.BOOT_RBA + setup_bytes // make_iso.SECTOR + 3
    defines = {'source_lba': start, 'prefix_blocks': offset // chunk, 'data_blocks': length // chunk,
               'disk_blocks': (offset + volume_bytes) // chunk,
               'virtio_crc': zlib.crc32(volume, zlib.crc32(virtio)),
               'ata_crc': zlib.crc32(volume, zlib.crc32(ata)), 'release_version': f'"{version}"'}
    setup = temp / 'setup.bin'
    subprocess.run(['nasm', '-f', 'bin', *(f'-D{k}={v}' for k, v in defines.items()),
                    root / 'src/boot/x86/setup.asm', '-o', setup], check=True)
    code = setup.read_bytes()
    require(len(code) == setup_bytes and code[510:512] == b'\x55\xaa', 'wrong El Torito layout')
    (temp / 'boot').write_bytes(code[:512])
    (temp / 'loader').write_bytes(code[1024:])
    (temp / 'empty').write_bytes(b'')
    files = {'VIRTIO.BIN': virtio, 'IDE.BIN': ata, 'DESKTOP.BIN': volume,
             'INSTALL.TXT': canonical(record), 'LICENSE.TXT': (root / 'LICENSE').read_bytes(),
             'NOTICE.TXT': (root / 'NOTICE').read_bytes()}
    cmd = [sys.executable, root / 'scripts/make_iso.py', '--boot', temp / 'boot', '--loader', temp / 'loader',
           '--loader-slot', str(setup_bytes - 1024), '--kernel', temp / 'empty', '--output', temp / 'setup.iso']
    for name, data in files.items():
        (temp / name).write_bytes(data)
        cmd.extend(['--file', f'{name}={temp / name}'])
    subprocess.run(cmd, check=True)
    image = temp / 'setup.iso'
    with image.open('rb') as iso:
        iso.seek(make_iso.BOOT_RBA * make_iso.SECTOR)
        require(iso.read(len(code)) == code, 'boot image mismatch')
        iso.seek(start * make_iso.SECTOR)
        for data in files.values():
            require(iso.read(len(data)) == data, 'installer media extent mismatch')
            iso.seek(-len(data) % make_iso.SECTOR, 1)
    record.update(iso_sha256=sha_file(image), iso_bytes=image.stat().st_size)
    image.chmod(0o644)
    image.replace(args.output)
    args.output.with_suffix('.json').write_bytes(canonical(record))
    print(json.dumps(record, sort_keys=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('virtio', 'ata', 'desktop', 'stock', 'dash', 'profile', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    require(args.output.suffix == '.iso' and not args.output.exists() and not args.output.is_symlink()
            and not args.output.with_suffix('.json').exists() and not args.output.with_suffix('.json').is_symlink(),
            'choose a new ISO and receipt path')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=args.output.parent) as folder:
        assemble(args, Path(folder), read_release_version(root / 'VERSION'))


if __name__ == '__main__':
    main()
