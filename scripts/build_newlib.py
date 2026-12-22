#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Optional newlib rebuild in a fresh private directory from locked source bytes."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

from archive_member_map import stream_digest
from newlib_patches import apply_patches, patch_root
from newlib_source import extract, load_lock, lock_path, root, snapshot


def build(args):
    lock = load_lock()
    if args.output is None:
        parent = Path(os.environ.get('CACHE', root / '.cache/xos_seed')).resolve()
        parent.mkdir(parents=True, exist_ok=True)
        work = Path(tempfile.mkdtemp(prefix=lock['source_directory'] + '-', dir=parent))
    else:
        work = args.output.absolute()
        work.mkdir(parents=True, exist_ok=False)
        work.chmod(0o700)
    inputs = work / 'inputs'
    inputs.mkdir()
    receipt = {'schema': 1, 'status': 'admitting_source',
               'source_lock_sha256': stream_digest(lock_path),
               'source_archive_sha256': lock['archive_sha256'],
               'source_archive_bytes': lock['archive_bytes'], 'source_url': lock['upstream_url'],
               'patches': {p.name: stream_digest(p) for p in sorted(patch_root.glob('*.patch'))},
               'commands': [], 'qualification': 'build only; no guest/runtime or licensing qualification'}
    try:
        source_archive = snapshot(args.archive, inputs)
        source = extract(source_archive, work)
        # No configure, make, patch or version probe runs before admission.
        apply_patches(source)
        build_dir, prefix = work / 'build', work / 'prefix'
        build_dir.mkdir()
        commands = ([str(source / 'configure'), '--target=x86_64-elf', '--prefix=' + str(prefix),
                     '--disable-multilib', '--disable-newlib-supplied-syscalls', '--disable-libgloss',
                     '--disable-newlib-io-long-double', '--disable-newlib-io-long-long',
                     '--disable-newlib-io-c99-formats', '--disable-newlib-io-pos-args'],
                    ['make', '-j' + str(args.jobs)], ['make', 'install'])
        receipt['status'] = 'building'
        for command, log in zip(commands, ('configure.log', 'make.log', 'install.log')):
            receipt['commands'].append({'argv': command, 'cwd': str(build_dir), 'log': log})
            with (work / log).open('w') as output:
                subprocess.run(command, cwd=build_dir, check=True,
                               stdout=output, stderr=subprocess.STDOUT)
        receipt['status'] = 'built_unqualified'
        print('Private prefix: ' + str(prefix / 'x86_64-elf'))
        print('Review before copying headers/libc.a/libm.a into src/third_party/newlib/x86_64-elf.')
        return work
    except BaseException as error:
        receipt['status'] = 'failed'
        receipt['error'] = type(error).__name__ + ': ' + str(error)
        raise
    finally:
        (work / 'receipt.json').write_text(json.dumps(receipt, sort_keys=True, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--archive', type=Path, help='existing archive; must match the repository source lock')
    parser.add_argument('--output', type=Path, help='new private build directory; default is unique under CACHE')
    parser.add_argument('--jobs', type=int, choices=range(1, 65), default=4)
    build(parser.parse_args())


if __name__ == '__main__':
    main()
