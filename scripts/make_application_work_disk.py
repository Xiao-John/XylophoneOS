#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Create a new work disk with a FAT exchange prefix and sealed application region."""
import argparse
import errno
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import uuid

from make_work_disk import create_fat32, make_image

ROOT = Path(__file__).resolve().parents[1]


def copy_sparse(source, output, offset):
    """Copy extents into a newly created zero-filled destination."""
    with source.open('rb', buffering=0) as inp:
        total = os.fstat(inp.fileno()).st_size
        cursor = 0
        while cursor < total:
            try:
                start = os.lseek(inp.fileno(), cursor, os.SEEK_DATA)
                end = min(total, os.lseek(inp.fileno(), start, os.SEEK_HOLE))
            except OSError as error:
                if error.errno == errno.ENXIO:
                    return
                if error.errno not in (errno.EINVAL, errno.ENOTSUP):
                    raise
                start, end = cursor, total
            inp.seek(start)
            output.seek(offset + start)
            while start < end:
                data = inp.read(min(1024 * 1024, end - start))
                if not data:
                    raise OSError('short source read')
                if any(data):
                    output.write(data)
                else:
                    output.seek(len(data), os.SEEK_CUR)
                start += len(data)
            cursor = end


def create(image, fat_mib, blocks, volume_uuid, build_output=None):
    image = Path(image)
    prefix_bytes = fat_mib * 1024 * 1024
    if fat_mib not in (0, 16) and not 512 <= fat_mib <= 2048:
        raise ValueError('FAT prefix must be 0, 16, or 512..2048 MiB')
    if blocks < 67 or blocks > ((1 << 63) - 1 - prefix_bytes) // 4096:
        raise ValueError('application region must have at least 67 blocks and fit signed 64-bit file offsets')
    parsed_uuid = uuid.UUID(hex=volume_uuid)
    if not parsed_uuid.int:
        raise ValueError('volume UUID must be nonzero')
    if image.exists() or image.is_symlink():
        raise FileExistsError(image)
    with tempfile.TemporaryDirectory(prefix='.xos_application_', dir=image.parent) as folder:
        directory = Path(folder)
        application = directory / 'application.img'
        command = [sys.executable, str(ROOT / 'scripts/application_volume_image.py')]
        if build_output:
            command += ['--output', str(build_output)]
        subprocess.run([*command, 'format', str(application), str(blocks), parsed_uuid.hex],
                       check=True, stdout=subprocess.DEVNULL)
        subprocess.run([*command, 'files-init', str(application), '0770', '--uid', '1', '--gid', '1'],
                       check=True, stdout=subprocess.DEVNULL)
        prefix = directory / 'fat.img'
        if fat_mib == 16:
            with prefix.open('xb') as output:
                output.write(make_image())
        elif fat_mib:
            create_fat32(prefix, fat_mib)
        new_image = directory / 'work.img'
        with new_image.open('xb') as output:
            output.truncate(prefix_bytes + blocks * 4096)
            if fat_mib:
                copy_sparse(prefix, output, 0)
            copy_sparse(application, output, prefix_bytes)
            output.flush()
            os.fsync(output.fileno())
        # Publish the finished inode exclusively; never replace an existing disk.
        os.link(new_image, image)
        descriptor = os.open(image.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
    return {'image': str(image), 'bytes': prefix_bytes + blocks * 4096,
            'volume_uuid': parsed_uuid.hex, 'application_volume_start': prefix_bytes // 4096,
            'application_volume_blocks': blocks, 'compatibility_uid': 1, 'compatibility_gid': 1}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--fat-mib', type=int, default=512,
                        help='FAT exchange prefix; 0 selects a whole-device application volume')
    parser.add_argument('--application-blocks', type=int, default=16384, help='region size in 4096-byte blocks (minimum 67)')
    parser.add_argument('--uuid', default=None, help='persistent nonzero volume UUID; generated if omitted')
    parser.add_argument('--output', type=Path, help='temporary host compilation directory')
    args = parser.parse_args()
    try:
        result = create(args.image, args.fat_mib, args.application_blocks,
                        args.uuid or uuid.uuid4().hex, args.output)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'make_application_work_disk: {error}\n')
    print(json.dumps(result, sort_keys=True))


if __name__ == '__main__':
    main()
