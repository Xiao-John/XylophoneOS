#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Run the real Files resource producer against a private FatFs image."""

import argparse
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from host_tools import gc_sections_flags, host_compiler

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from make_work_disk import make_image
from resource_capacity_manifest import write_resource_profile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--descriptor-capacity', type=int)
    parser.add_argument('--files-handle-capacity', type=int)
    parser.add_argument('--files-description-capacity', type=int)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    with TemporaryDirectory(prefix='xos_f20_files_host_') as scratch:
        output = Path(scratch)
        image = output / 'work.img'
        image.write_bytes(make_image())
        header = write_resource_profile(output / 'include', args.descriptor_capacity,
                                        files_handle_capacity=args.files_handle_capacity,
                                        files_description_capacity=args.files_description_capacity)
        includes = [header.parent.parent, ROOT / 'src/shared/include',
                    ROOT / 'src/user/include', ROOT / 'src/third_party/fatfs']
        flags = [host_compiler(), '-std=c++20', '-O1', '-g', '-ffunction-sections', '-fdata-sections']
        flags.extend(f'-I{path}' for path in includes)
        if args.sanitize:
            flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer']
        objects = []
        for path in ('src/third_party/fatfs/ff.c', 'src/user/services/fatfs_unicode.cpp',
                     'src/user/loader/elf.cpp', 'src/user/sdk/file_client.cpp'):
            source = ROOT / path
            destination = output / f'{source.stem}.o'
            source_flags = ['-x', 'c++', '-w'] if source.suffix == '.c' else []
            subprocess.run([*flags, *source_flags, '-c', source, '-o', destination], check=True)
            objects.append(destination)
        binary = output / 'observer'
        subprocess.run([*flags, ROOT / 'tests/fixtures/file_semantics/files_resource_observation_host.cpp',
                        *objects, *gc_sections_flags(), '-o', binary], check=True)
        subprocess.run([binary, image], check=True)


if __name__ == '__main__':
    main()
