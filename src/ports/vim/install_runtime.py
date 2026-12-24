#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Stage a receipt-verified full Vim runtime onto an offline XOS work disk."""
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'scripts'))
from xypm_image import Disk


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build', type=Path, required=True, help='output from build_probe.py')
    p.add_argument('--disk', type=Path, required=True, help='offline FAT image; must not be in use')
    args = p.parse_args()
    runtime = args.build / 'runtime'
    receipt = json.loads((args.build / 'receipt.json').read_text())
    paths = sorted(runtime.rglob('*'))
    if not runtime.is_dir() or any(p.is_symlink() or not (p.is_dir() or p.is_file()) for p in paths):
        raise ValueError('invalid runtime tree')
    files = [p for p in paths if p.is_file()]
    tree = hashlib.sha256()
    for path in files:
        tree.update(path.relative_to(runtime).as_posix().encode() + b'\0' + hashlib.sha256(path.read_bytes()).digest())
    if len(files) != receipt['runtime_files'] or tree.hexdigest() != receipt['runtime_tree_sha256']:
        raise ValueError('runtime does not match build receipt')
    target = '/usr/share/vim/vim91'
    if receipt.get('runtime_guest_path') != target:
        raise ValueError('candidate expects a different runtime path')
    with tempfile.TemporaryDirectory(prefix='xos-vim-runtime-stage-') as folder:
        with closing(Disk(args.disk, Path(folder))) as disk:
            for directory in ('/usr', '/usr/share', '/usr/share/vim'):
                existing = disk.info(directory)
                if existing is None:
                    disk.command('mkdir', directory)
                elif not existing['directory']:
                    raise ValueError('runtime parent is not a directory: ' + directory)
            if disk.info(target) is not None:
                raise ValueError('runtime destination already exists: ' + target)
            disk.command('mkdir', target)
            for path in sorted((p for p in paths if p.is_dir()), key=lambda p: len(p.parts)):
                disk.command('mkdir', target + '/' + path.relative_to(runtime).as_posix())
            for path in files:
                disk.command('import', target + '/' + path.relative_to(runtime).as_posix(), path)
            disk.command('sync')
    print('Installed %d runtime files at %s' % (len(files), target))


if __name__ == '__main__':
    main()
