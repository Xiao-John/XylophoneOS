#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check a Desktop ISO against its installed files and the four offline relink kits."""

import argparse
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory

from make_iso import SECTOR
from xypm_format import load_json, require, sha_file
from xypm_image import Disk, load_db, validate_dependencies, verify_files

desktop = {'mobius.elf': 'mobius.elf', 'mobius_session.elf': 'mobius-session.elf',
           'qt_demo.elf': 'qt_demo.elf', 'notes.elf': 'notes.elf'}


def read_root(image):
    """The Desktop producer emits a single-sector ISO9660 root directory."""
    image.seek(16 * SECTOR)
    header = image.read(SECTOR)
    require(header[:7] == b'\x01CD001\x01', 'invalid ISO descriptor')
    image.seek(struct.unpack_from('<I', header, 158)[0] * SECTOR)
    records = image.read(SECTOR)
    entries = {}
    offset = 0
    while offset < SECTOR and records[offset]:
        size = records[offset]
        require(size >= 34 and offset + size <= SECTOR, 'invalid ISO record')
        record = records[offset:offset+size]
        offset += size
        if record[25] & 2:
            continue
        filename = record[33:33+record[32]].decode('ascii').removesuffix(';1')
        require(filename not in entries, 'duplicate ISO member')
        entries[filename] = (struct.unpack_from('<I', record, 2)[0] * SECTOR, struct.unpack_from('<I', record, 10)[0])
    return entries


def verify(iso, materials):
    record = load_json(iso.with_suffix('.json'))
    require(sha_file(iso) == record['iso_sha256'] and iso.stat().st_size == record['iso_bytes'], 'ISO changed')
    product = materials / 'desktop'
    profile = product / 'notices/sdk_profile.json'
    require(sha_file(profile) == record['profile_sha256'], 'wrong release SDK profile')
    programs = {}
    receipts = {}
    for name, folder in [('desktop', product), *((tool, materials / 'tools' / tool)
                                               for tool in ('dash', 'xypm', 'daily'))]:
        manifest = load_json(folder / 'manifest.json')
        receipts[name] = sha_file(folder / 'manifest.json')
        require(all(not p.is_symlink() for p in folder.rglob('*')), 'linked relink input')
        actual = {p.relative_to(folder).as_posix(): sha_file(p) for p in folder.rglob('*')
                  if p.is_file() and p != folder / 'manifest.json'}
        require(actual == manifest['files'], 'relink input mismatch: ' + name)
        if name == 'desktop':
            require(set(manifest['programs']) == set(desktop) and manifest['sdk_manifest_sha256'] == record['sdk_sha256'],
                    'wrong Qt product selection')
            programs.update({desktop[k]: v['elf_sha256'] for k, v in manifest['programs'].items()})
        elif name == 'daily':
            require(len(manifest['programs']) == 13 and manifest['daily_xpk_sha256'] ==
                    record['packages']['xos.daily_utilities'], 'wrong daily package')
            programs.update({k: v['elf_sha256'] for k, v in manifest['programs'].items()})
        else:
            programs[name] = manifest['reference']
    require(len(programs) == 19 and all(programs.get(Path(k).name) == v for k, v in record['programs'].items()),
            'shipped program list differs')
    with TemporaryDirectory() as work, iso.open('rb') as stream:
        files = read_root(stream)
        start, size = files['INSTALL.TXT']
        stream.seek(start)
        require(json.loads(stream.read(size)) == {k: v for k, v in record.items()
                                                  if k not in ('iso_bytes', 'iso_sha256')}, 'wrong ISO receipt')
        start, size = files['DESKTOP.BIN']
        require(0 < size == record['volume_bytes'] <= 512 << 20, 'unexpected desktop volume size')
        stream.seek(start)
        disk = Path(work) / 'volume.img'
        with disk.open('xb') as output:
            output.write(stream.read(size))
            require(output.tell() == size, 'truncated desktop')
            output.truncate(512 << 20)
        with Disk(disk, Path(work), True) as fs:
            db = load_db(fs, load_json(profile), require_initialized=True)
            validate_dependencies(db)
            require({k: v['sha256'] for k, v in db['packages'].items()} == record['packages']
                    and verify_files(fs, db) == record['files'], 'installed file inventory differs')
            for program, digest in programs.items():
                require(sha_file(fs.export('/usr/bin/' + program)) == digest, 'wrong program: ' + program)
    require(sha_file(iso) == record['iso_sha256'], 'ISO changed during verification')
    print(json.dumps({'version': record['version'], 'iso_sha256': record['iso_sha256'],
                      'installed_files': record['files'], 'programs': len(programs), 'manifests': receipts}))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', required=True, type=Path)
    parser.add_argument('--materials', required=True, type=Path)
    arguments = parser.parse_args()
    verify(arguments.iso, arguments.materials)
